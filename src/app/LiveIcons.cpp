// (Not in the original.) The Xbox Live screen's icons: see LiveIcons.h.
//
// Each icon is a few shapes (circles, ellipses, thick lines, rounded boxes)
// given as distances: a pixel's cover is how far inside the nearest edge it
// is, so the edges come out smooth without drawing them larger first. The
// shapes are laid out on a 1 x 1 square and scaled to the texture.
#include "LiveIcons.h"

#include <math.h>
#include <string.h>

#include "../render/Draw.h"
#include "../render/Texture.h"
#include "../skin/SkinColors.h"

#if !defined(UX_WIN32)
#include <xgraphics.h>
#endif

namespace
{

struct Point
{
	float x, y;
};

float Length(float x, float y)
{
	return sqrtf(x * x + y * y);
}

float Min(float a, float b)
{
	return a < b ? a : b;
}

float Max(float a, float b)
{
	return a > b ? a : b;
}

// The distances (negative inside).
float Circle(Point p, float cx, float cy, float r)
{
	return Length(p.x - cx, p.y - cy) - r;
}

// A line from a to b, w thick (round ends).
float Line(Point p, float ax, float ay, float bx, float by, float w)
{
	float dx = bx - ax, dy = by - ay;
	float t = ((p.x - ax) * dx + (p.y - ay) * dy) / (dx * dx + dy * dy);
	t = Max(0.0f, Min(1.0f, t));
	return Length(p.x - (ax + t * dx), p.y - (ay + t * dy)) - w * 0.5f;
}

// A box (corners rounded by r).
float Box(Point p, float x0, float y0, float x1, float y1, float r)
{
	float cx = (x0 + x1) * 0.5f, cy = (y0 + y1) * 0.5f;
	float hx = (x1 - x0) * 0.5f - r, hy = (y1 - y0) * 0.5f - r;
	float qx = fabsf(p.x - cx) - hx, qy = fabsf(p.y - cy) - hy;
	return Length(Max(qx, 0.0f), Max(qy, 0.0f)) + Min(Max(qx, qy), 0.0f) - r;
}

// A person, centered on cx, cy at scale s: a head over shoulders (the top
// of an ellipse, cut off flat).
float Person(Point p, float cx, float cy, float s)
{
	float head = Circle(p, cx, cy - 0.17f * s, 0.13f * s);
	float rx = 0.27f * s, ry = 0.22f * s, by = cy + 0.25f * s;
	float ex = (p.x - cx) / rx, ey = (p.y - by) / ry;
	float body = (Length(ex, ey) - 1.0f) * Min(rx, ry);
	body = Max(body, p.y - (cy + 0.25f * s));   // (flat below)
	return Min(head, body);
}

// A ring around cx, cy (radius r, w thick) from angle a0 to a1 (radians,
// clockwise from the right, y down).
float Arc(Point p, float cx, float cy, float r, float w, float a0, float a1)
{
	float a = atan2f(p.y - cy, p.x - cx);
	if (a < a0)
		a += 6.2831853f;
	if (a >= a0 && a <= a1)
		return fabsf(Length(p.x - cx, p.y - cy) - r) - w * 0.5f;
	float e0 = Length(p.x - (cx + r * cosf(a0)), p.y - (cy + r * sinf(a0)));
	float e1 = Length(p.x - (cx + r * cosf(a1)), p.y - (cy + r * sinf(a1)));
	return Min(e0, e1) - w * 0.5f;
}

// A triangle (its three corners, either winding).
float Triangle(Point p, Point a, Point b, Point c)
{
	Point v[3] = {a, b, c};
	float d = 1e9f;
	float sign = 1.0f;
	int inside = 0;
	for (int i = 0; i < 3; i++)
	{
		Point e0 = v[i], e1 = v[(i + 1) % 3];
		d = Min(d, Line(p, e0.x, e0.y, e1.x, e1.y, 0.0f));
		float cross = (e1.x - e0.x) * (p.y - e0.y) - (e1.y - e0.y) * (p.x - e0.x);
		inside += cross > 0.0f ? 1 : -1;
	}
	if (inside == 3 || inside == -3)
		sign = -1.0f;
	return d * sign;
}

struct Layers
{
	float picture;   // the shape in the text color
	float accent;    // in the accent color (over the picture)
	float gap;       // cut out of the picture (around the accent, between people)
};

Layers Shapes(int icon, Point p)
{
	Layers l;
	l.picture = l.accent = l.gap = 1e9f;
	switch (icon)
	{
	case LIVE_ICON_FRIENDS:
		// One behind the other, a gap between them.
		l.accent = Person(p, 0.63f, 0.44f, 0.78f);
		l.picture = Person(p, 0.41f, 0.53f, 1.0f);
		l.gap = Person(p, 0.41f, 0.53f, 1.0f) - 0.045f;
		l.accent = Max(l.accent, -l.gap);
		l.gap = 1e9f;
		break;
	case LIVE_ICON_SIGN_OUT:
	{
		// A door (open on the right), an arrow leaving it.
		float door = Min(Min(Line(p, 0.24f, 0.22f, 0.24f, 0.78f, 0.075f), Line(p, 0.24f, 0.22f, 0.52f, 0.22f, 0.075f)),
		                 Min(Line(p, 0.24f, 0.78f, 0.52f, 0.78f, 0.075f), Line(p, 0.52f, 0.22f, 0.52f, 0.34f, 0.075f)));
		door = Min(door, Line(p, 0.52f, 0.66f, 0.52f, 0.78f, 0.075f));
		l.picture = door;
		Point a = {0.86f, 0.5f}, b = {0.68f, 0.34f}, c = {0.68f, 0.66f};
		l.accent = Min(Line(p, 0.38f, 0.5f, 0.72f, 0.5f, 0.09f), Triangle(p, a, b, c));
		break;
	}
	case LIVE_ICON_NEW_ACCOUNT:
		l.picture = Person(p, 0.42f, 0.5f, 1.05f);
		l.accent = Min(Line(p, 0.74f, 0.58f, 0.74f, 0.86f, 0.09f), Line(p, 0.6f, 0.72f, 0.88f, 0.72f, 0.09f));
		l.gap = Box(p, 0.55f, 0.53f, 0.93f, 0.91f, 0.08f);
		break;
	case LIVE_ICON_RECOVER:
	{
		l.picture = Person(p, 0.42f, 0.5f, 1.05f);
		// Most of a ring, an arrowhead at its end.
		float ring = Arc(p, 0.73f, 0.72f, 0.13f, 0.065f, -1.2f, 3.6f);
		float end = 3.6f;
		float ex = 0.73f + 0.13f * cosf(end), ey = 0.72f + 0.13f * sinf(end);
		Point a = {ex - 0.07f, ey + 0.02f}, b = {ex + 0.07f, ey + 0.02f}, c = {ex, ey - 0.09f};
		l.accent = Min(ring, Triangle(p, a, b, c));
		l.gap = Circle(p, 0.73f, 0.72f, 0.23f);
		break;
	}
	case LIVE_ICON_DASHBOARD:
		l.picture = Min(Min(Box(p, 0.2f, 0.2f, 0.47f, 0.47f, 0.05f), Box(p, 0.53f, 0.2f, 0.8f, 0.47f, 0.05f)),
		                Box(p, 0.2f, 0.53f, 0.47f, 0.8f, 0.05f));
		l.accent = Box(p, 0.53f, 0.53f, 0.8f, 0.8f, 0.05f);
		break;
	default:
		l.picture = Person(p, 0.5f, 0.5f, 1.15f);
		break;
	}
	return l;
}

// How much of the pixel a shape covers, from its distance (in pixels).
float Cover(float distance, float pixel)
{
	float c = 0.5f - distance / pixel;
	return c < 0.0f ? 0.0f : c > 1.0f ? 1.0f : c;
}

DWORD Blend(DWORD under, DWORD over, float amount)
{
	// (over's own alpha counted.)
	float a = amount * (float)(over >> 24) / 255.0f;
	DWORD out = 0;
	for (int shift = 0; shift < 32; shift += 8)
	{
		float u = (float)((under >> shift) & 0xFF), o = (float)((over >> shift) & 0xFF);
		if (shift == 24)
			o = 255.0f;
		DWORD v = (DWORD)(u + (o - u) * a + 0.5f);
		out |= (v > 255 ? 255 : v) << shift;
	}
	return out;
}

} // namespace

void DrawLiveIconArt(int icon, int size, DWORD tile, DWORD border, DWORD picture, DWORD accent, DWORD *pixels)
{
	float pixel = 1.0f / (float)size;
	for (int y = 0; y < size; y++)
	{
		for (int x = 0; x < size; x++)
		{
			Point p = {((float)x + 0.5f) * pixel, ((float)y + 0.5f) * pixel};
			// The tile: a rounded square with a border, its edge smooth.
			float outer = Box(p, 0.02f, 0.02f, 0.98f, 0.98f, 0.14f);
			DWORD color = 0;
			color = Blend(color, border, Cover(outer, pixel));
			color = Blend(color, tile | 0xFF000000, Cover(outer + 0.035f, pixel));
			if (outer + 0.035f < pixel)
			{
				Layers l = Shapes(icon, p);
				color = Blend(color, picture, Cover(Max(l.picture, -l.gap), pixel));
				color = Blend(color, accent, Cover(l.accent, pixel));
			}
			// (The tile's own edge keeps its smoothness: alpha from the outer shape.)
			DWORD alpha = (DWORD)(Cover(outer, pixel) * 255.0f + 0.5f);
			pixels[y * size + x] = (color & 0x00FFFFFF) | (alpha << 24);
		}
	}
}

// ---- The textures ----------------------------------------------------------

#define ICON_SIZE 64

static IDirect3DTexture8 *s_icons[LIVE_ICON_COUNT];
static DWORD s_colors[4];   // the skin's colors they were drawn in

void FreeLiveIcons()
{
	for (int i = 0; i < LIVE_ICON_COUNT; i++)
	{
		if (s_icons[i] != NULL)
			s_icons[i]->Release();
		s_icons[i] = NULL;
	}
}

IDirect3DTexture8 *GetLiveIcon(int icon)
{
	if (icon < 0 || icon >= LIVE_ICON_COUNT || g_pd3dDevice == NULL)
		return NULL;
	DWORD colors[4] = {g_colorScheme.DIALOG_INNER_BACKCOLOR, g_colorScheme.DIALOG_INNER_BORDERCOLOR,
	                   g_colorScheme.OPTION_TEXTCOLOR, g_colorScheme.CAPTION_TEXTCOLOR};
	if (memcmp(colors, s_colors, sizeof(colors)) != 0)
	{
		// (Another skin: drawn again.)
		FreeLiveIcons();
		memcpy(s_colors, colors, sizeof(colors));
	}
	if (s_icons[icon] != NULL)
		return s_icons[icon];
	static DWORD s_pixels[ICON_SIZE * ICON_SIZE];
	DrawLiveIconArt(icon, ICON_SIZE, colors[0], colors[1], colors[2], colors[3], s_pixels);
	IDirect3DTexture8 *texture = NULL;
	if (FAILED(g_pd3dDevice->CreateTexture(ICON_SIZE, ICON_SIZE, 1, 0, D3DFMT_A8R8G8B8, 0, &texture)) ||
	    texture == NULL)
		return NULL;
	D3DLOCKED_RECT locked;
	if (FAILED(texture->LockRect(0, &locked, NULL, 0)))
	{
		texture->Release();
		return NULL;
	}
#if !defined(UX_WIN32)
	// (The Xbox's textures are swizzled.)
	XGSwizzleRect(s_pixels, 0, NULL, locked.pBits, ICON_SIZE, ICON_SIZE, NULL, 4);
#else
	for (int y = 0; y < ICON_SIZE; y++)
		memcpy((BYTE *)locked.pBits + y * locked.Pitch, s_pixels + y * ICON_SIZE, ICON_SIZE * 4);
#endif
	texture->UnlockRect(0);
	s_icons[icon] = texture;
	return texture;
}
