// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <windows.h>

#include "model_document.h"

namespace cad {

// Renders a square thumbnail for a 3D model (STL/STEP shaded solid, or STEP
// edge wireframe fallback when no faces could be tessellated) with an opaque
// paper background. HBITMAP is owned by the caller.
bool RenderModelThumbnail(const ModelDocument& doc, int size, HBITMAP* outBitmap);

// Test/debug helper: renders the same thumbnail to a PNG file.
bool RenderModelThumbnailPng(const ModelDocument& doc, int size, const wchar_t* pngPath);

// Renders once, optionally saves the image as PNG (thumbnail cache) and returns
// a GDI HBITMAP for the shell.
bool RenderModelThumbnailAndSave(const ModelDocument& doc, int size,
                                 const wchar_t* cachePngPath, HBITMAP* outBitmap);

}  // namespace cad