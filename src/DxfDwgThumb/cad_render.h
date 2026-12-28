// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <windows.h>
#include <wincodec.h>

#include "cad_document.h"

namespace cad {

// Initializes the process-wide GDI+ token used by the helpers below.
bool InitGraphics();

// Renders a square thumbnail with an opaque paper background. The returned
// HBITMAP is owned by the caller (DeleteObject). alphaType is always WTSAT_RGB.
bool RenderThumbnail(const Document& doc, int size, HBITMAP* outBitmap);

// Test/debug helper: writes the same thumbnail to a PNG file.
bool RenderThumbnailPng(const Document& doc, int size, const wchar_t* pngPath);

// Renders once, optionally saves the image as PNG (thumbnail cache) and returns
// a GDI HBITMAP for the shell.
bool RenderThumbnailAndSave(const Document& doc, int size,
                            const wchar_t* cachePngPath, HBITMAP* outBitmap);

// Loads a previously cached PNG. Fails if the file is missing/corrupt or its
// dimensions do not match `size`.
bool LoadThumbnailFromPng(const wchar_t* pngPath, int size, HBITMAP* outBitmap);

}  // namespace cad