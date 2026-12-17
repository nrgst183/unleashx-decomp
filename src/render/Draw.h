// Screen scaling (Screen.cpp) and 2D drawing helpers (Draw.cpp),
// 0x0009E1D4-0x000A3744.
#pragma once

#include "../common/Platform.h"
#include "D3D.h"   // (D3DPRESENT_PARAMETERS, for PacedPresentParameters)

struct IDirect3DTexture8;
class CXBFont;
typedef DWORD D3DCOLOR;

// The screen area (CAppSettings::m_viewport).
void GetScreenOrigin(float *x, float *y);                    // 0x0009E1D4
void GetScreenSize(float *width, float *height);             // 0x0009E216
void GetScreenEnd(float *right, float *bottom);              // 0x0009E258
struct SScreenRect
{
	DWORD x, y, width, height;
};
SScreenRect GetScreenRect();                                 // 0x0009E2A8
// A texture over the whole screen area.
void DrawTextureFullScreen(IDirect3DTexture8 *texture, float alpha);   // 0x000A282E
// A texture drawn 1:1 from its top left (texel coordinates, so a linear
// texture) with whole-pixel edges, at alpha: the loading picture.
HRESULT DrawShade(IDirect3DTexture8 *texture, float x, float y, float width, float height, float alpha);   // 0x0009FE5C
// DrawShade over the screen area.
void DrawShadeFullScreen(IDirect3DTexture8 *texture, float alpha);   // 0x000A0371

// Skin coordinates (laid out for m_nSkinWidth x m_nSkinHeight) to screen
// coordinates. Any pointer can be NULL. With base640x480 the sizes are
// relative to 640x480 instead. Quirk: nothing changes (not even the
// offset) when the screen is the skin's size; zero sizes stay zero.
void ScaleToScreen(float *x, float *width, float *y, float *height, BOOL base640x480);   // 0x0009E34E
// (Not in the original.) A screen's rectangle in 640x480 units, as
// ScaleToScreen with base640x480, except that on a picture wider than 4:3
// (16:9, the Windows build's window) it takes the picture's whole width
// with the same margins at its sides, rather than staying in the 4:3
// middle. For the full screens (file manager, settings, system info...).
void ScaleToScreenWide(float *x, float *width, float *y, float *height);
// The picture's shape (width / height) as seen, when it isn't the skins'
// 4:3: the Windows build's window, the Xbox's widescreen modes (16:9); else
// 0 (the Xbox's 4:3 modes, as the original). Then ScaleToScreen scales
// evenly (the layout centered, at its own shape, rather than stretched) and
// the 3D view has the picture's shape. (Screen.cpp)
extern float g_fPictureAspect;
// A pixel's width as seen, by its height: 1, but less than 1 for 720x480
// shown at 16:9. (Screen.cpp)
extern float g_fPixelShape;
// The same for whole numbers (zeros stay zero).
void ScaleToScreenInt(DWORD *x, DWORD *y, DWORD *width, DWORD *height);  // 0x0009E4D4
// x, y, width, height; the position rounds down, the size up.
void ScaleRectToScreen(int *rect);                                       // 0x0009FDCC

// (Not in the original.) The device's parameters as given to Direct3D: on
// the Xbox, strict vsync for the no-vsync modes. The menu draws far faster
// than the TV shows frames, so without it the GPU and CPU drew several
// frames a refresh for nothing; the setting itself (and the video page)
// stay as they are. out is filled and returned. (Draw.cpp)
D3DPRESENT_PARAMETERS *PacedPresentParameters(const D3DPRESENT_PARAMETERS *params, D3DPRESENT_PARAMETERS *out);
// Device::Reset with those. (Draw.cpp)
HRESULT ResetDevice(const D3DPRESENT_PARAMETERS *params);
// (Not in the original.) Before handing the Xbox to another program: waits
// for the GPU to finish everything, so no frame is left queued for a
// vertical blank when the next program sets the GPU up. (Draw.cpp)
void QuiesceForLaunch();

// A D3DMATRIX that scales, rotates (radians, about X, Y and Z) and
// translates. The original takes matrix in esi.
void BuildWorldMatrix(float *matrix, float x, float y, float z, float scaleX, float scaleY, float scaleZ,
                      float rotationX, float rotationY, float rotationZ);   // 0x0009F342

// A transformed screen vertex (D3DFVF_XYZRHW).
struct SScreenVertex
{
	float x, y, z, rhw;
};
// A filled convex polygon (a triangle fan) and its outline; a color of 0
// skips that part. (DrawRect and the others build on it.)
HRESULT DrawPolygon(const SScreenVertex *vertices, UINT count, D3DCOLOR fillColor, D3DCOLOR borderColor,
                    float alpha, DWORD lineWidth);                           // 0x000A0A87

// Flat-colored primitives (Draw.cpp). Colors are ARGB; a color of 0 skips
// that part. alpha (0..1) replaces or scales the fill's alpha.
HRESULT DrawRect(float x, float y, float width, float height, D3DCOLOR borderColor, D3DCOLOR fillColor,
                 float alpha, DWORD borderWidth);                            // 0x000A087B
HRESULT DrawFrame(float x, float y, float width, float height, D3DCOLOR color, DWORD lineWidth);   // 0x000A1D37
void DimScreen(float alpha);                                                 // 0x000A1A39
// A filled rectangle from (left, top) to (right, bottom) with an outline
// when borderColor differs: the file and FTP lists' selection bar.
// (left in xmm2, top in xmm3, right in xmm4, fillColor in ebx)
HRESULT DrawSelectionBox(float left, float top, float right, float bottom, D3DCOLOR borderColor,
                         D3DCOLOR fillColor);                                    // 0x0009AD67
// Clips drawing to the rectangle (cut at the display's edges); disabled, or
// an empty rectangle, clears the clipping.
void SetScissorRect(BOOL enable, float x, float y, float width, float height);   // 0x0009F2B2
// Dialog frame: a box with cut corners.
void DrawBevelBox(float x, float y, float width, float height, D3DCOLOR borderColor, D3DCOLOR fillColor,
                  float alpha, DWORD lineWidth);                             // 0x000A1BBF
// A dialog window: a tab-shaped outer box and an inner panel between the
// caption (captionHeight) and the button row (footerHeight), margin in
// from the sides. The original takes width in xmm7.
void DrawWindowFrame(float x, float y, float width, float height, float margin, float captionHeight,
                     float footerHeight, D3DCOLOR borderColor, D3DCOLOR fillColor, D3DCOLOR innerBorderColor,
                     D3DCOLOR innerFillColor, DWORD borderWidth, DWORD innerBorderWidth);   // 0x000A10D2
// A message box button: an outlined octagon with a filled one inside. The
// original takes x in xmm0.
void DrawButtonBox(float x, float y, float width, float height, D3DCOLOR borderColor, D3DCOLOR fillColor,
                   DWORD lineWidth);                                         // 0x000A1518
// direction: 1 up, 2 down, 3 left, 4 right
HRESULT DrawTriangle(float x, float y, float width, float height, int direction, D3DCOLOR borderColor,
                     D3DCOLOR fillColor, float alpha);                       // 0x000A0D78
HRESULT DrawGradientRect(float x, float y, float width, float height, D3DCOLOR color1, D3DCOLOR color2,
                         BOOL vertical, D3DCOLOR frameColor);                // 0x000A1F08
// A texture stretched over the rectangle (a zero size uses the texture's),
// with alpha 0..1, rotated by angle degrees and scaled by scale[2] (NULL =
// 1, 1) around center (relative to x, y and scaled to the screen in place;
// NULL = the middle).
HRESULT DrawTexture(IDirect3DTexture8 *texture, float x, float y, float width, float height, float alpha,
                    float *center, float angle, const float *scale);   // 0x000A246F
// A progress bar: an octagon (3-pixel cuts) in backColor/borderColor, and
// inside it, 3 pixels in, the filled part (percent 0-100): fill1, or a
// gradient from fill2 to fill1 when gradient is set and they differ.
HRESULT DrawProgressBar(float x, float y, float width, float height, float percent, D3DCOLOR borderColor,
                        D3DCOLOR backColor, D3DCOLOR fill1, D3DCOLOR fill2, BYTE gradient);   // 0x000A2897
// "text..." in a centered box, with animated dots.
HRESULT DrawBusyBox(CXBFont *font, const wchar_t *text);                     // 0x000A1D70

// The progress boxes (ProgressBox.cpp). A box with a title (with counting
// dots), up to two lines and a progress bar (percent; below 0 for none),
// then with showTimes the elapsed and remaining time and the rate.
// height 0: fit the parts; width 0: the screen's less 70. The original
// takes font in ebx.
// The FTP manager's, with the bytes transferred above the bar.
void DrawTransferBox(CXBFont *font, float x, float y, float width, float height, const wchar_t *title,
                     const wchar_t *line1, const wchar_t *line2, float percent, BOOL showTimes);   // 0x000A3267
// The file operations', with a second bar for the overall progress of
// copies and moves (totalPercent).
void DrawProgressBox(CXBFont *font, float x, float y, float width, float height, const wchar_t *title,
                     const wchar_t *file, const wchar_t *line2, float percent, float totalPercent,
                     BOOL showTimes);                                          // 0x000A2D02
// Unused: a caption bar over 80% of the width with text in it.
HRESULT DrawCaptionBar(CXBFont *font, const wchar_t *text, float x, float y, float width,
                       float height);                                          // 0x000A2163
