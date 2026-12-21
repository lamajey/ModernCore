// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include "../core/samp_detect.h"

#include <stddef.h>
#include <stdint.h>
#include <windows.h>

namespace mc::ui {

void InitOverlayController();
void SetOverlayCursorContext(HWND hwnd, bool (*extD3dCursorVisFn)());
void TickOverlayController();
void ShutdownOverlayController();

// Returns true if the message was consumed by the ModernCore overlay / settings drawer.
bool HandleOverlayWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

// Publishes the clickable HUD Telegram link rect from the renderer (in swapchain coordinates).
void SetHudTgLinkRect(int32_t x0, int32_t y0, int32_t x1, int32_t y1, int32_t sw, int32_t sh);
bool IsHudTgLinkHovered();

// Internal hooks between overlay_controller.cpp and overlay_commands.cpp.
bool TryRegisterMcCommand();
bool IsMcCommandRegistered();
SampCommandEditResult ApplyMcCommandName(const char *name);
void ToggleOverlayMenu();

} // namespace mc::ui
