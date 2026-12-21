// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <emmintrin.h>

namespace mc::gfx {

class RetainedFrustum {
public:
	explicit RetainedFrustum(const float (&planes)[6][4])
	{
		__m128 a = _mm_loadu_ps(planes[0]), b = _mm_loadu_ps(planes[1]);
		__m128 c = _mm_loadu_ps(planes[2]), d = _mm_loadu_ps(planes[3]);
		_MM_TRANSPOSE4_PS(a, b, c, d);
		m_side = {a, b, c, d};

		// Duplicate the last two planes so the same comparison can consume every lane.
		a = c = _mm_loadu_ps(planes[4]);
		b = d = _mm_loadu_ps(planes[5]);
		_MM_TRANSPOSE4_PS(a, b, c, d);
		m_depth = {a, b, c, d};
	}

	bool Contains(const float sphere[4]) const
	{
		const __m128 s = _mm_loadu_ps(sphere);
		const __m128 x = _mm_shuffle_ps(s, s, _MM_SHUFFLE(0, 0, 0, 0));
		const __m128 y = _mm_shuffle_ps(s, s, _MM_SHUFFLE(1, 1, 1, 1));
		const __m128 z = _mm_shuffle_ps(s, s, _MM_SHUFFLE(2, 2, 2, 2));
		const __m128 radius = _mm_shuffle_ps(s, s, _MM_SHUFFLE(3, 3, 3, 3));
		const __m128 limit = _mm_xor_ps(_mm_add_ps(radius, _mm_set1_ps(0.5f)), _mm_set1_ps(-0.0f));
		return !Outside(m_side, x, y, z, limit) && !Outside(m_depth, x, y, z, limit);
	}

	bool ContainsOrUnbounded(const float sphere[4]) const
	{
		return (sphere[3] <= 0.0f) || Contains(sphere);
	}

private:
	struct Planes {
		__m128 x, y, z, d;
	};

	static __forceinline bool Outside(const Planes &p, __m128 x, __m128 y, __m128 z, const __m128 &limit)
	{
		const __m128 xy = _mm_add_ps(_mm_mul_ps(p.x, x), _mm_mul_ps(p.y, y));
		const __m128 distance = _mm_add_ps(_mm_add_ps(xy, _mm_mul_ps(p.z, z)), p.d);
		return _mm_movemask_ps(_mm_cmplt_ps(distance, limit)) != 0;
	}

	Planes m_side, m_depth;
};

} // namespace mc::gfx
