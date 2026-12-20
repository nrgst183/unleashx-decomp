// (Not in the original.) The Xbox Live screen's own icons: original line
// art drawn when needed, in the skin's colors (a tile in its inner dialog
// colors, the picture in its text color, the accent in its caption color),
// so they suit any skin. See LiveIcons.cpp.
#pragma once

#include "../common/Platform.h"

enum LiveIcon
{
	LIVE_ICON_FRIENDS,        // two people
	LIVE_ICON_SIGN_OUT,       // an arrow out of a door
	LIVE_ICON_NEW_ACCOUNT,    // a person and a plus
	LIVE_ICON_RECOVER,        // a person and a turning arrow
	LIVE_ICON_DASHBOARD,      // four tiles
	LIVE_ICON_ACCOUNT,        // a person
	LIVE_ICON_COUNT
};

// The icon's pixels, size x size, 0xAARRGGBB, top row first. (Pure, for
// the textures and the host checks.)
void DrawLiveIconArt(int icon, int size, DWORD tile, DWORD border, DWORD picture, DWORD accent, DWORD *pixels);

// The icon as a texture in the current skin's colors (made again when they
// change); NULL if it can't be made.
IDirect3DTexture8 *GetLiveIcon(int icon);
// Frees them (the dashboard's cleanup).
void FreeLiveIcons();
