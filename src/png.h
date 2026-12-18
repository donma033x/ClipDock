// ClipDock - WIC helpers: DIB/CF_BITMAP normalization, PNG encode/decode. Original code.
#pragma once
#include "common.h"

// Normalize a CF_DIBV5 / CF_DIB clipboard handle to 32bpp BGRA top-down pixels.
// Alpha is forced opaque (clipboard DIBs often carry garbage alpha).
bool DibToRgba(HGLOBAL hDib, std::vector<uint8_t>& out, int& w, int& h);
// Normalize an HBITMAP (CF_BITMAP) the same way.
bool BitmapToRgba(HBITMAP hb, std::vector<uint8_t>& out, int& w, int& h);
// Encode 32bpp BGRA pixels to a PNG file via WIC. Fails cleanly if WIC/encoder missing.
bool PngEncodeToFile(const wchar_t* path, const uint8_t* rgba, int w, int h);
// Decode a PNG file via WIC back to 32bpp BGRA (test verification path).
bool PngDecodeFile(const wchar_t* path, std::vector<uint8_t>& out, int& w, int& h);
// True when WIC PNG encoder is available (checked once).
bool WicPngAvailable();
// Decode any WIC-supported image file (png/jpg/bmp/gif/tiff...) to 32bpp BGRA,
// alpha forced opaque. Refuses before pixel allocation when w*h*4 exceeds maxBytes.
bool WicDecodeFileToRgba(const wchar_t* path, std::vector<uint8_t>& out, int& w, int& h, size_t maxBytes);
