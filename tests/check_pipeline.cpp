// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include <process.h>

int main()
{
	const auto rc = _wspawnlp(_P_WAIT, L"powershell.exe", L"powershell.exe", L"-NoProfile", L"-NonInteractive",
	                          L"-ExecutionPolicy", L"Bypass", L"-File", L"tests\\check_pipeline.ps1",
	                          static_cast<const wchar_t *>(nullptr));
	return rc == 0 ? 0 : 1;
}
