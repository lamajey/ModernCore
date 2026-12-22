// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <atomic>
#include <d3d11.h>

namespace mc::gfx {

// A map load can miss the reuse pool hundreds of times before any texture retires.
// Only prepare descriptors previously requested in a burst, never game pixels or context work.
class MapTextureReserve {
public:
	MapTextureReserve() = default;
	MapTextureReserve(const MapTextureReserve &) = delete;
	MapTextureReserve &operator=(const MapTextureReserve &) = delete;
	~MapTextureReserve() { Stop(); }

	static bool Supported(ID3D11Device *dev, bool arizona, bool virtualOrHybrid, unsigned vramMb)
	{
		if (!dev || !arizona || virtualOrHybrid || vramMb < 1792u ||
		    (dev->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED)) return false;
		D3D11_FEATURE_DATA_THREADING threading{};
		return SUCCEEDED(dev->CheckFeatureSupport(D3D11_FEATURE_THREADING, &threading, sizeof(threading))) &&
		       threading.DriverConcurrentCreates;
	}

	bool Start(ID3D11Device *dev)
	{
		if (m_work || m_disabled.load(std::memory_order_acquire) || !dev || (dev->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED)) return false;
		m_work = CreateThreadpoolWork(&Fill, this, nullptr);
		if (!m_work) return false;
		m_device = dev;
		dev->AddRef();
		return true;
	}

	void Stop()
	{
		if (!m_work) return;
		m_disabled.store(true, std::memory_order_release);
		WaitForThreadpoolWorkCallbacks(m_work, TRUE);
		CloseThreadpoolWork(m_work);
		m_work = nullptr;
		Clear();
		m_device->Release();
		m_device = nullptr;
	}

	// [SimThread] A busy worker, empty bin or unsupported description uses normal creation.
	bool Take(const D3D11_TEXTURE2D_DESC &td, ID3D11Texture2D *&tex, ID3D11ShaderResourceView *&srv,
	          ID3D11ShaderResourceView *&mip0)
	{
		if (!m_work || m_disabled.load(std::memory_order_acquire) || td.Format != DXGI_FORMAT_BC1_UNORM ||
		    td.BindFlags != D3D11_BIND_SHADER_RESOURCE || td.MiscFlags || td.Usage != D3D11_USAGE_DEFAULT ||
		    td.ArraySize != 1 || td.CPUAccessFlags || td.SampleDesc.Count != 1 || td.SampleDesc.Quality ||
		    !td.Width || !td.Height || td.Width > 512 || td.Height > 512 || !td.MipLevels ||
		    ((td.Width | td.Height) & 3u) || !TryAcquireSRWLockExclusive(&m_lock)) return false;
		if (m_disabled.load(std::memory_order_acquire)) {
			ReleaseSRWLockExclusive(&m_lock);
			return false;
		}
		bool hit = false;
		for (auto &bin : m_bins) {
			if (!bin.desc.Width) bin.desc = td;
			if (bin.desc.Width != td.Width || bin.desc.Height != td.Height || bin.desc.MipLevels != td.MipLevels) continue;
			if (bin.demand < kBatch) ++bin.demand;
			m_dirty = true;
			if (bin.ready) {
				auto &entry = bin.entries[--bin.ready];
				tex = entry.tex;
				srv = entry.srv;
				mip0 = entry.mip0;
				entry = {};
				hit = true;
				++m_hits;
			}
			break;
		}
		ReleaseSRWLockExclusive(&m_lock);
		return hit;
	}

	unsigned Hits() const { return m_hits; }

	// [SimThread] Publish demand after submission, outside the burst that measured it.
	void EndFrame(bool trim)
	{
		if (!m_work) return;
		if (trim) m_disabled.store(true, std::memory_order_release);
		if ((!m_dirty && !trim) || !TryAcquireSRWLockExclusive(&m_lock)) {
			if (trim) m_dirty = true;
			return;
		}
		m_dirty = false;
		bool need = m_disabled.load(std::memory_order_acquire);
		if (need && m_busy) {
			ReleaseSRWLockExclusive(&m_lock);
			return;
		}
		for (auto &bin : m_bins) {
			if (bin.demand >= 2 && bin.demand > bin.goal) {
				// Charge in 64 KiB chunks, including room for BC1 mip levels and block alignment.
				const unsigned bytes = bin.desc.Width * bin.desc.Height / 2u;
				const unsigned pages = 1u + (bytes + (bin.desc.MipLevels > 1 ? bytes / 3u : 0)) / 65536u;
				while (bin.goal < bin.demand && pages <= m_freePages) {
					m_freePages -= pages;
					++bin.goal;
				}
			}
			bin.demand = 0;
			if (!bin.goal) bin.desc = {};
			if (bin.ready < bin.goal) need = true;
		}
		const bool launch = need && !m_busy;
		if (launch) m_busy = true;
		ReleaseSRWLockExclusive(&m_lock);
		if (launch) SubmitThreadpoolWork(m_work);
	}

private:
	struct Entry {
		ID3D11Texture2D *tex = nullptr;
		ID3D11ShaderResourceView *srv = nullptr, *mip0 = nullptr;

		void Release()
		{
			if (mip0) mip0->Release();
			if (srv) srv->Release();
			if (tex) tex->Release();
			*this = {};
		}
	};

	static constexpr unsigned kBatch = 16;
	struct Bin {
		D3D11_TEXTURE2D_DESC desc{};
		Entry entries[kBatch]{};
		unsigned ready = 0, demand = 0, goal = 0;
	};

	bool Create(const D3D11_TEXTURE2D_DESC &td, Entry &out)
	{
		if (FAILED(m_device->CreateTexture2D(&td, nullptr, &out.tex))) return false;
		D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
		sd.Format = td.Format;
		sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
		sd.Texture2D.MipLevels = td.MipLevels;
		if (FAILED(m_device->CreateShaderResourceView(out.tex, &sd, &out.srv))) return false;
		if (td.MipLevels == 1) return true;
		sd.Texture2D.MipLevels = 1;
		return SUCCEEDED(m_device->CreateShaderResourceView(out.tex, &sd, &out.mip0));
	}

	void Clear()
	{
		for (auto &bin : m_bins)
			while (bin.ready) bin.entries[--bin.ready].Release();
	}

	static void CALLBACK Fill(PTP_CALLBACK_INSTANCE, void *context, PTP_WORK)
	{
		auto &self = *static_cast<MapTextureReserve *>(context);
		for (;;) {
			Bin *request = nullptr;
			AcquireSRWLockExclusive(&self.m_lock);
			if (!self.m_disabled.load(std::memory_order_acquire)) {
				for (auto &bin : self.m_bins) {
					if (bin.ready < bin.goal) { request = &bin; break; }
				}
			}
			if (!request) {
				if (self.m_disabled.load(std::memory_order_acquire)) {
					// Once disabled, no consumer may enter. Release outside the lock.
					ReleaseSRWLockExclusive(&self.m_lock);
					self.Clear();
					return;
				}
				self.m_busy = false;
			}
			ReleaseSRWLockExclusive(&self.m_lock);
			if (!request) return;
			Entry entry;
			if (!self.Create(request->desc, entry)) {
				entry.Release();
				self.m_disabled.store(true, std::memory_order_release);
				continue;
			}
			AcquireSRWLockExclusive(&self.m_lock);
			request->entries[request->ready++] = entry;
			ReleaseSRWLockExclusive(&self.m_lock);
		}
	}

	ID3D11Device *m_device = nullptr; // [WorkerRO] Retained until work stops.
	PTP_WORK m_work = nullptr; // [SimThread]
	std::atomic<bool> m_disabled{false}; // [SimThread, Worker]
	unsigned m_freePages = 256; // [SimThread] 16 MiB of estimated GPU storage.
	bool m_dirty = false; // [SimThread]
	unsigned m_hits = 0; // [SimThread]
	SRWLOCK m_lock = SRWLOCK_INIT;
	bool m_busy = false; // [m_lock]
	Bin m_bins[16]{}; // [m_lock] A bin's descriptor is immutable once populated.
};

} // namespace mc::gfx
