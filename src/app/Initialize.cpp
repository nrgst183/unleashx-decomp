// CUnleashX::Initialize: startup. Sets up Direct3D, mounts the drives,
// loads the resources and Config.xml on threads behind the splash screen
// (or a recovery screen if resources are missing), picks the video mode,
// starts sound, the skin, the background threads and the startup password,
// plays the skin's intro movie, then fades the splash out and applies the
// screen calibration.
#include <cstdio>
#include <cstring>
#include <cwchar>

#include "../audio/AudioDevice.h"
#include "../common/FileUtil.h"
#include "../common/XboxKernel.h"
#include "../common/StrUtil.h"
#include "../input/Gamepad.h"
#include "../media/WMVideoPlayer.h"
#include "../render/D3D.h"
#include "../render/Draw.h"
#include "../render/Texture.h"
#include "../settings/AppSettings.h"
#include "../settings/ConfigLoader.h"
#include "../skin/Skin.h"
#include "../skin/SkinColors.h"
#include "../system/Drives.h"
#include "../system/SystemControl.h"
#include "../system/XSettings.h"
#include "../system/XbeLaunch.h"
#include "../ui/Language.h"
#include "../ui/MenuDialogs.h"
#include "../ui/StringIds.h"
#include "FtpEvents.h"
#include "Screens.h"
#include "UnleashX.h"
#include "XboxLive.h"

// XRegisterThreadNotifyRoutine's record (the routine at +8).
struct SThreadNotification
{
	void *reserved[2];
	void(__stdcall *routine)(BOOL create);
};
static SThreadNotification s_threadNotify;          // 0x00270FA4
#ifndef _XBOX
void XRegisterThreadNotifyRoutine(SThreadNotification *notification, BOOL registerIt);
#endif
// BACK plus a trigger at boot: not a real action, so the BACK handling below
// is skipped.
static const int ACTION_HANDLED_AT_BOOT = 0x30;

#ifndef _XBOX
BOOL GetExitCodeThread(HANDLE thread, DWORD *exitCode);
DWORD ResumeThread(HANDLE thread);
#endif

// The device's default states for the 3D background.
static void SetDefaultRenderStates()
{
	// (The original writes most of these into D3D's state cache.)
	g_pd3dDevice->SetTextureStageState(0, D3DTSS_MAGFILTER, D3DTEXF_LINEAR);
	g_pd3dDevice->SetTextureStageState(0, D3DTSS_MINFILTER, D3DTEXF_LINEAR);
	g_pd3dDevice->SetTextureStageState(1, D3DTSS_MAGFILTER, D3DTEXF_LINEAR);
	g_pd3dDevice->SetTextureStageState(1, D3DTSS_MINFILTER, D3DTEXF_LINEAR);
	g_pd3dDevice->SetTextureStageState(0, D3DTSS_ADDRESSU, D3DTADDRESS_WRAP);
	g_pd3dDevice->SetTextureStageState(0, D3DTSS_ADDRESSV, D3DTADDRESS_WRAP);
	g_pd3dDevice->SetRenderState(D3DRS_DITHERENABLE, TRUE);
	g_pd3dDevice->SetRenderState(D3DRS_ZENABLE, TRUE);
	g_pd3dDevice->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
	g_pd3dDevice->SetRenderState(D3DRS_SHADEMODE, D3DSHADE_GOURAUD);
	g_pd3dDevice->SetRenderState(D3DRS_ZBIAS, 0);
	g_pd3dDevice->SetRenderState(D3DRS_MULTISAMPLEANTIALIAS, TRUE);
	g_pd3dDevice->SetRenderState(D3DRS_MULTISAMPLEMASK, 0xFFFFFFFF);
	g_pd3dDevice->SetRenderState(D3DRS_COLORWRITEENABLE, D3DCOLORWRITEENABLE_ALL);
	// TODO: a few more deferred states are cleared (cache slots 0x00150B94-
	// 0x00150BAC) and one is set to -1 (0x00150BDC).
}

static void SetIdentity(float *m)
{
	for (int i = 0; i < 16; i++)
		m[i] = (i % 5 == 0) ? 1.0f : 0.0f;
}

// The splash image's shape (width / height), 0 if unknown.
static float s_fSplashAspect = 0.0f;
// The picture's shape while the splash shows: the mode the dash started
// in. (Taken once: m_d3dpp's flags change to the new mode's before the
// device does, mid-fade, and the image jumped in size.)
static float s_fSplashScreenAspect = 0.0f;

// The splash image in UnleashX's media folder, from the first name that
// loads: the skin's (Splash, saved there with the skin) then the dash's own
// (UXSplash), each a .jpg or a .png. (Not in the original, which read
// Splash.jpg else UXSplash.jpg.) The 0.39 release's own UXSplash.jpg is
// passed over for UXSplash.png, the traced logo (assets/logo); a
// UXSplash.jpg of your own still comes first.
static IDirect3DTexture8 *LoadSplashImage(IDirect3DDevice8 *device)
{
	static const char *const names[] = {"Splash.jpg", "Splash.png", "UXSplash.jpg", "UXSplash.png"};
	static const DWORD STOCK_SPLASH_SIZE = 14409;   // the 0.39 UXSplash.jpg
	for (int i = 0; i < (int)(sizeof(names) / sizeof(names[0])); i++)
	{
		std::string path = "E:\\UDATA\\9e115330\\0064122817A8\\";
		path.append(names[i]);
		HANDLE file = CreateFileA(path.c_str(), GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
		                          FILE_ATTRIBUTE_NORMAL, NULL);
		if (file == INVALID_HANDLE_VALUE)
			continue;
		DWORD size = GetFileSize(file, NULL);
		CloseHandle(file);
		if (i == 2 && size == STOCK_SPLASH_SIZE)
			continue;
		// One level, at its own size (rounded up to a power of 2).
		SImageInfo image;
		memset(&image, 0, sizeof(image));
		IDirect3DTexture8 *texture = NULL;
		if (D3DXCreateTextureFromFileExA(device, path.c_str(), D3DX_DEFAULT, D3DX_DEFAULT, 1, 0, (D3DFORMAT)-1, 1,
		                                 D3DX_DEFAULT, D3DX_FILTER_NONE, 0, XDK_CAST(D3DXIMAGE_INFO *, &image), NULL,
		                                 &texture) == S_OK &&
		    texture != NULL)
		{
			s_fSplashAspect = image.width > 0 && image.height > 0 ? (float)image.width / (float)image.height : 0.0f;
			return texture;
		}
	}
	return NULL;
}

void CUnleashX::DrawSplash(float alpha, const D3DDISPLAYMODE &mode)
{
	if (m_bSplashIsScreen)
	{
		DrawSavedScreen(m_pSplash, mode.Width, mode.Height, alpha);
		return;
	}
	// (Not in the original, which stretched the image over the screen.) The
	// image keeps its shape, filling the screen: its sides (or top and
	// bottom) are cut off rather than squeezed. A 4:3 image on a 16:9
	// screen loses some of its top and bottom; a 16:9 one on 4:3, its sides.
	float x = 0.0f, y = 0.0f, width = (float)mode.Width, height = (float)mode.Height;
	float screen = s_fSplashScreenAspect > 0.0f ? s_fSplashScreenAspect : width / height;
	if (s_fSplashAspect > 0.0f)
	{
		if (s_fSplashAspect > screen)
		{
			width *= s_fSplashAspect / screen;
			x = ((float)mode.Width - width) * 0.5f;
		}
		else
		{
			height *= screen / s_fSplashAspect;
			y = ((float)mode.Height - height) * 0.5f;
		}
	}
	DrawTexture(m_pSplash, x, y, width, height, alpha, NULL, 0.0f, NULL);
}

// 0x000EC94A
HRESULT CUnleashX::Initialize()
{
	g_dwBootTicks[BOOT_INITIALIZE] = GetTickCount();
	g_hExitEvent = CreateEventA(NULL, FALSE, FALSE, NULL);
	g_pSettings->SetDefaults();
	g_bFrameDrawn = FALSE;

	// The 3D background: world, view (from 2 in front, slightly above),
	// a white material.
	SetIdentity(m_worldMatrix);
	g_pd3dDevice->SetTransform(D3DTS_WORLD, XDK_CAST(const D3DMATRIX *, m_worldMatrix));
	SetIdentity(m_viewMatrix);
	float eye[3] = {0.0f, 0.01f, -2.0f};
	float at[3] = {0.0f, 0.1f, 0.0f};
	float up[3] = {0.0f, 1.0f, 0.0f};
	D3DXMatrixLookAtLH(XDK_CAST(D3DXMATRIX *, m_viewMatrix), XDK_CAST(const D3DXVECTOR3 *, eye), XDK_CAST(const D3DXVECTOR3 *, at), XDK_CAST(const D3DXVECTOR3 *, up));
	g_pd3dDevice->SetTransform(D3DTS_VIEW, XDK_CAST(const D3DMATRIX *, m_viewMatrix));
	D3DMATERIAL8 material;
	XBUtil_InitMaterial(&material, 1.0f, 1.0f, 1.0f, 1.0f);
	g_pd3dDevice->SetMaterial(&material);
	s_threadNotify.routine = ThreadNotifyRoutine;
	XRegisterThreadNotifyRoutine(XDK_CAST(PXTHREAD_NOTIFICATION, &s_threadNotify), TRUE);

	// The drives: the one we run from (F: or G: turn those on), C:, and
	// when run from DVD, E: and the Z: cache.
	if (g_pSettings->m_strHomePath.size() != 0)
	{
		char drive = (char)toupper(StrLeft(g_pSettings->m_strHomePath, 1)[0]);
		if (drive == 'F')
		{
			g_pSettings->m_prefs.m_bEnableDriveF = TRUE;
			SetDriveFMapped(TRUE);
		}
		else if (drive == 'G')
		{
			g_pSettings->m_prefs.m_bEnableDriveF = TRUE;
			g_pSettings->m_prefs.m_bEnableDriveG = TRUE;
			SetDriveFMapped(TRUE);
			SetDriveGMapped(TRUE);
			MountDrive('F');
		}
		MountDrive(drive);
	}
	MountDrive('C');
	if (g_pSettings->m_bRunFromDVD)
	{
		MountDrive('E');
		Sleep(5);
		if (GetFileAttributesA("C:\\") == INVALID_FILE_ATTRIBUTES && GetFileAttributesA("E:\\") == INVALID_FILE_ATTRIBUTES)
			m_bNoHardDisk = TRUE;
		MountDrive('Z');
	}
	g_pd3dDevice->GetViewport((D3DVIEWPORT8 *)&g_pSettings->m_viewport);

	// The resources and Config.xml load on threads.
	HANDLE resourceThread = (HANDLE)_beginthreadex(NULL, 0, LoadResources, this, 0, NULL);
	SetThreadPriority(resourceThread, 1);
	WaitForSingleObject(resourceThread, m_bNoHardDisk ? (DWORD)-1 : 5);
	HANDLE thread = (HANDLE)_beginthreadex(NULL, 0, ConfigLoaderThread, NULL, 0, NULL);
	SetThreadPriority(thread, 1);
	Sleep(1);

	// The splash: what the previous program left on screen, else
	// Splash or UXSplash (.jpg or .png) in UnleashX's E:\UDATA folder
	// (LoadSplashImage). BACK held skips it.
	m_pSplash = NULL;
	CaptureSavedScreen(&m_pSplash, m_pd3dDevice);
	SetDefaultRenderStates();
	BOOL waitResources = FALSE;   // (never set: the config thread is already running)
	BOOL waitConfig = TRUE;
	BOOL waitStartup = FALSE;
	D3DDISPLAYMODE mode;
	g_pd3dDevice->GetDisplayMode(&mode);
	UpdateGamepads(this);
	int action = g_gamepadInput.GetAction();
	if (m_pSplash == NULL && action != INPUT_BACK)
	{
		MountDrive('E');
		try
		{
			m_pSplash = LoadSplashImage(m_pd3dDevice);
			if (m_pSplash != NULL)
			{
				m_bSplashIsScreen = FALSE;
				s_fSplashScreenAspect = (float)mode.Width / (float)mode.Height;
#ifndef UX_WIN32
				s_fSplashScreenAspect = (m_d3dpp.Flags & D3DPRESENTFLAG_WIDESCREEN) ? 16.0f / 9.0f : 4.0f / 3.0f;
#endif
			}
		}
		catch (...)
		{
			m_pSplash = NULL;
		}
	}
	else
	{
		m_bSplashIsScreen = TRUE;
	}

	// Show the splash (fading out over 80 frames) until the threads are
	// done: the config loader, then the startup thread.
	int fade = 80;
	m_fSplashAlpha = 1.0f;
	for (;;)
	{
		try
		{
			CD3DLock d3dLock;   // (the resources load on threads meanwhile)
			g_pd3dDevice->Clear(0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 0xFF000000, 1.0f, 0);
			if (m_pSplash == NULL)
			{
				Sleep(1);
			}
			else if (fade != 0)
			{
				m_fSplashAlpha = (float)fade * 0.0125f;
				DrawSplash(m_fSplashAlpha, mode);
			}
			g_pd3dDevice->Swap(0);
		}
		catch (...)
		{
		}
		// (Fix: the splash stays up while the dash loads, and fades once
		// it's ready (below). It faded a step each pass of this loop, so
		// when passes went quickly it was gone before the menu, leaving
		// the screen black.)

		if (waitResources)
		{
			if (WaitForSingleObject(resourceThread, 40) != 0)
			{
				Sleep(10);
				continue;
			}
			CloseHandle(resourceThread);
			waitResources = FALSE;
			waitConfig = TRUE;
			thread = (HANDLE)_beginthreadex(NULL, 0, ConfigLoaderThread, NULL, 0, NULL);
			if (thread == NULL || thread == INVALID_HANDLE_VALUE)
			{
				ConfigLoaderThread(this);
				thread = NULL;
			}
		}
		else if (waitConfig)
		{
			if (WaitForSingleObject(thread, 30) != 0)
			{
				Sleep(10);
				continue;
			}
			waitConfig = FALSE;
			waitStartup = TRUE;
			g_dwBootTicks[BOOT_CONFIG] = GetTickCount();
			CloseHandle(thread);
			// From DVD: a Z: cache with under 5MB free is formatted.
			if (g_pSettings->m_bRunFromDVD)
			{
				SDriveInfo *z = GetDriveInfo('Z');
				if (z != NULL && z->freeBytes < 5000000)
					FormatDrive('Z');
			}
			thread = (HANDLE)_beginthreadex(NULL, 0, StartupThread, NULL, 0, NULL);
			if (thread == NULL || thread == INVALID_HANDLE_VALUE)
			{
				StartupThread(this);
				thread = NULL;
			}
			else
			{
				SetThreadPriority(thread, 1);
			}
		}
		else if (waitStartup)
		{
			if (thread != NULL)
			{
				if (WaitForSingleObject(thread, 30) != 0)
				{
					Sleep(10);
					continue;
				}
				CloseHandle(thread);
			}
			g_dwBootTicks[BOOT_SPLASH_DONE] = GetTickCount();
			break;
		}
		else
		{
			Sleep(10);
		}
	}

	if (action == INPUT_NONE)
	{
		UpdateGamepads(this);
		action = g_gamepadInput.GetAction();
	}
	WaitForSingleObject(resourceThread, 60000);
	g_dwBootTicks[BOOT_RESOURCES] = GetTickCount();
	DWORD missing = 0;
	GetExitCodeThread(resourceThread, &missing);
	CloseHandle(resourceThread);

	// Required resources missing: delete the unpacked "Media" save (U:,
	// then X:) and try again on a fresh utility drive; if
	// that fails too, a recovery screen with FTP on 192.168.0.100 for 5
	// minutes, then the MS dashboard.
	if (missing != 0)
	{
		if (XDeleteSaveGame("U:\\", L"Media"))
			XDeleteSaveGame("X:\\", L"Media");
		XMountUtilityDrive(TRUE);
		if (LoadResources(this) != 0)
		{
			MountAllDrives();
			SNetworkSettings &network = g_pSettings->m_network;
			network.m_bEnable = TRUE;
			network.m_bDHCP = FALSE;
			network.m_strIP = "192.168.0.100";
			network.m_strSubnet = "255.255.255.0";
			g_pSettings->m_prefs.m_bSNTPSync = FALSE;
			g_pSettings->m_ftp.m_bEnable = TRUE;
			unsigned threadId;
			_beginthreadex(NULL, 0x10000, NetworkThread, NULL, 0, &threadId);
			DWORD deadline = GetTickCount() + 300000;
			CXBFont *font = &m_fonts[1];
			for (;;)
			{
				g_pd3dDevice->Clear(0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 0xFF000000, 1.0f,
				                    0);
				DrawTextCentered(font, 320.0f, 240.0f, L"Not all required resources can be loaded.", 0xFFFFFFFF,
				                 XBFONT_CENTER_X | XBFONT_CENTER_Y);
				DrawTextCentered(font, 320.0f, 280.0f, L"This is usually caused by lack of HD space on E:\\ or X:\\.",
				                 0xFFFFFFFF, XBFONT_CENTER_X | XBFONT_CENTER_Y);
				DrawTextCentered(font, 320.0f, 320.0f,
				                 L"You can try FTPing (192.168.0.100:21) and correct the problem.", 0xFFFFFFFF,
				                 XBFONT_CENTER_X | XBFONT_CENTER_Y);
				g_pd3dDevice->Swap(0);
				Sleep(500);
				if (deadline < GetTickCount())
					break;
				if (g_bFtpLaunchPending)
				{
					LaunchXbeImage(g_strFtpLaunchPath.c_str(), NULL);
					g_bFtpLaunchPending = FALSE;
				}
			}
			LaunchXbeImage("C:\\XboxBoxDash.xbe", NULL);
			return E_FAIL;
		}
	}

	MountAllDrives();
	XSetFileCacheSize(0x100000);
	// Input is read from the merged gamepad (all ports) and remote.
	g_gamepadInput.m_pFixedGamepad = &m_defaultGamepad;
	g_gamepadInput.m_pFixedRemote = &m_defaultIR;
	g_pd3dDevice->GetViewport((D3DVIEWPORT8 *)&g_pSettings->m_viewport);
	g_pSettings->m_nSkinWidth = g_pSettings->m_viewport.Width;
	g_pSettings->m_nSkinHeight = g_pSettings->m_viewport.Height;
	if (action == INPUT_NONE)
	{
		UpdateGamepads(this);
		action = g_gamepadInput.GetAction();
	}
	if (RunBootShortcut(action))
		RebootToDashboard();

	// The video mode. BACK held at boot: with a trigger, switch the Xbox
	// to NTSC (right) or PAL (left) and reboot; anyway, start in 640x480
	// with the default settings.
	BOOL reset = FALSE;
	if (action == INPUT_BACK)
	{
		DWORD standard = XGetVideoStandard();
		if (m_defaultGamepad.bAnalogButtons[7] != 0)
		{
			if (standard != XC_VIDEO_STANDARD_NTSC_M)
			{
				SetVideoStandard(0x400100);
				RebootToDashboard();
				g_pSettings->m_video.m_bPAL = FALSE;
				reset = TRUE;
			}
			action = ACTION_HANDLED_AT_BOOT;
		}
		else if (m_defaultGamepad.bAnalogButtons[6] != 0)
		{
			if (standard != XC_VIDEO_STANDARD_PAL_I)
			{
				SetVideoStandard(0x800300);
				RebootToDashboard();
				g_pSettings->m_video.m_bPAL = TRUE;
				reset = TRUE;
			}
			action = ACTION_HANDLED_AT_BOOT;
		}
	}
	SVideoSettings &video = g_pSettings->m_video;
	if (video.m_bFastRefresh)
	{
		m_d3dpp.FullScreen_PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
	}
	else
	{
		m_d3dpp.FullScreen_PresentationInterval = D3DPRESENT_INTERVAL_ONE_OR_IMMEDIATE;
		reset = TRUE;
	}
	if (video.m_bPAL)
	{
		reset = TRUE;
		m_dwScreenHeight = 576;
		m_dwScreenWidth = 640;
		if ((g_dwVideoFlags & XC_VIDEO_FLAGS_WIDESCREEN) && video.m_bWidescreen)
		{
			m_dwScreenWidth = 720;
			m_d3dpp.Flags |= D3DPRESENTFLAG_WIDESCREEN;
		}
		m_d3dpp.FullScreen_RefreshRateInHz = 0;
		if (action != INPUT_BACK && (g_dwVideoFlags & XC_VIDEO_FLAGS_PAL_60Hz) && video.m_bUsePAL60)
		{
			m_dwScreenHeight = 480;
			m_d3dpp.FullScreen_RefreshRateInHz = 60;
		}
	}
	else if (action != INPUT_BACK)
	{
		if ((g_dwVideoFlags & XC_VIDEO_FLAGS_WIDESCREEN) && video.m_bWidescreen)
		{
			reset = TRUE;
			m_dwScreenWidth = 720;
			m_d3dpp.Flags |= D3DPRESENTFLAG_WIDESCREEN;
		}
		// HDTV modes need the HD AV pack.
		if (XGetAVPack() == XC_AV_PACK_HDTV)
		{
			BYTE flags = (BYTE)g_dwVideoFlags;
			if ((flags & XC_VIDEO_FLAGS_HDTV_480p) && video.m_bUse480p)
			{
				m_dwScreenWidth = 720;
				m_dwScreenHeight = 480;
				reset = TRUE;
				m_d3dpp.Flags |= D3DPRESENTFLAG_PROGRESSIVE;
			}
			if ((flags & XC_VIDEO_FLAGS_HDTV_1080i) && video.m_bUse1080i)
			{
				if (m_d3dpp.Flags & D3DPRESENTFLAG_PROGRESSIVE)
					m_d3dpp.Flags &= ~D3DPRESENTFLAG_PROGRESSIVE;
				m_d3dpp.Flags = D3DPRESENTFLAG_WIDESCREEN | D3DPRESENTFLAG_INTERLACED;
				m_dwScreenWidth = 1920;
				m_dwScreenHeight = 1080;
				m_d3dpp.FullScreen_PresentationInterval = 0;
				m_d3dpp.FullScreen_RefreshRateInHz = 0;
				reset = TRUE;
			}
			else if ((flags & XC_VIDEO_FLAGS_HDTV_720p) && video.m_bUse720p)
			{
				m_d3dpp.Flags = D3DPRESENTFLAG_WIDESCREEN | D3DPRESENTFLAG_PROGRESSIVE;
				m_dwScreenWidth = 1280;
				m_dwScreenHeight = 720;
				reset = TRUE;
			}
		}
	}
	BOOL defaults = FALSE;
	// (Not in the original.) Right stick held: the frame stats (XBAppRun.cpp).
	if (action == INPUT_RTHUMB_CLICK)
		g_bShowFrameStats = TRUE;
	if (action == INPUT_LTHUMB_CLICK)
	{
		// Left stick held: no vsync this run.
		m_d3dpp.FullScreen_PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
		reset = TRUE;
	}
	if (action == INPUT_BACK)
	{
		defaults = TRUE;
		g_pSettings->SetDefaults();
		reset = TRUE;
		m_d3dpp.BackBufferWidth = 640;
		m_d3dpp.BackBufferHeight = 480;
		m_d3dpp.Flags = D3DPRESENTFLAG_INTERLACED;
	}
	else if (video.m_bUse16bit)
	{
		m_d3dpp.BackBufferFormat = D3DFMT_LIN_X1R5G5B5;
		reset = TRUE;
	}
#ifndef UX_WIN32
	// (Not in the original, which stretched the skins' 4:3 layout across a
	// 16:9 picture: the orb, kept round, then sat a third further from the
	// menu than the skin has it. As the Windows build: the layout scaled
	// evenly and centered, and the 3D view 16:9. The 4:3 modes are as they
	// were.)
	if ((m_d3dpp.Flags & D3DPRESENTFLAG_WIDESCREEN) && m_dwScreenWidth != 0 && m_dwScreenHeight != 0)
	{
		g_fPictureAspect = 16.0f / 9.0f;
		g_fPixelShape = g_fPictureAspect * (float)m_dwScreenHeight / (float)m_dwScreenWidth;
	}
	else
	{
		g_fPictureAspect = 0.0f;
		g_fPixelShape = 1.0f;
	}
#endif
	D3DXMatrixPerspectiveFovLH(XDK_CAST(D3DXMATRIX *, m_projMatrix), 1.1423974f,
	                           g_fPictureAspect > 0.0f ? g_fPictureAspect : 4.0f / 3.0f, 1.0f, 200.0f);
	g_pd3dDevice->SetTransform(D3DTS_PROJECTION, XDK_CAST(const D3DMATRIX *, m_projMatrix));

	// Sound: 5.1 if the Xbox is on stereo, the HRTF and the effects image
	// (dsstdfx.bin in the data folder, or one level up).
	if (g_pSettings->m_audio.m_bEnable51 && (XGetAudioFlags() & 0xFFFF) == 0)
		DirectSoundOverrideSpeakerConfig(2);
	g_pDirectSound = CAudioDevice::GetInstance()->GetDirectSound();
	if (g_pDirectSound != NULL)
	{
		DirectSoundUseLightHRTF();
		std::string effects = g_pSettings->m_strDataPath;
		if (StrRight(effects, 1).compare("\\") != 0)
			effects.append("\\");
		effects.append("dsstdfx.bin");
		if (!FileExists(effects.c_str()))
		{
			StrReplaceAll(effects, "9e115330\\", "");
			if (!FileExists(effects.c_str()))
				effects.clear();
		}
		if (effects.size() != 0)
		{
			DWORD loc[2] = {3, 4};
			XAudioDownloadEffectsImage(effects.c_str(), XDK_CAST(LPCDSEFFECTIMAGELOC, loc), 0, NULL);
		}
	}
	m_bStartMusic = g_pDirectSound != NULL;
	CreateOrbBuffer();
	InitOrb();

	// The skin. skincheck.dat is there while one loads: if it's still there
	// at the next start, that skin locked up and the default is used.
	BOOL skinLoading = FALSE;
	BOOL skinOK = TRUE;
	std::string check;
	std::string skin;
	ResolvePath("skincheck.dat", check);
	const std::string &name = g_pSettings->m_prefs.m_strSkinName;
	if (FileExists(check.c_str()) && !g_pSettings->m_bRunFromDVD)
	{
		skinOK = FALSE;
		g_skin.SetDefaultMainLayout();
		g_colorScheme.Load(&g_config);
	}
	else if (name.size() == 0 || StrCmpNoCase(name, "[Default]") == 0)
	{
		g_skin.SetDefaultMainLayout();
		g_colorScheme.Load(&g_config);
	}
	else
	{
		if (!g_pSettings->m_bRunFromDVD)
			WriteTextFile(check.c_str(), " ", FALSE);
		// A full path, a built-in skin, or a folder under the skins path:
		// its skin.xml, else the first .zip in it.
		int internal = -1;
		BOOL folder;
		if (StrFind(name, ":\\") != -1)
		{
			skin = name;
			folder = TRUE;
		}
		else
		{
			internal = FindInternalSkin(name.c_str());
			if (internal == -1)
			{
				ResolvePath(g_pSettings->m_prefs.m_strSkinPath.c_str(), skin);
				if (skin.size() != 0)
					StrAddBackslash(skin);
				skin.append(name);
			}
			else
			{
				skin = name;
			}
			folder = internal == -1;
		}
		if (folder)
		{
			StrAddBackslash(skin);
			skin.append("skin.xml");
			if (!FileExists(skin.c_str()))
			{
				CFileFinder finder;
				StrReplaceAll(skin, "\\skin.xml", "");
				const char *zip = finder.FindFirst(skin.c_str(), "*.zip");
				if (zip != NULL)
				{
					skin.append("\\");
					skin.append(zip);
				}
				else
				{
					skin.clear();
				}
			}
		}
		if (skin.size() == 0)
		{
			g_skin.SetDefaultMainLayout();
			g_colorScheme.Load(&g_config);
		}
		else
		{
			g_skin.BeginLoad(skin.c_str());
			skinLoading = TRUE;
			if (!g_skin.m_bColorScheme)
				g_colorScheme.Load(&g_config);
		}
	}
	if (wcslen(g_pSettings->m_szDiscTitle) == 0)
		wcscpy(g_pSettings->m_szDiscTitle, L"UnleashX Xbox Launcher");

	// The clock prompt after a cold boot.
	if (g_bColdBoot)
	{
		m_pClockEditor = new CClockEditor;
		if (m_pClockEditor != NULL && FAILED(m_pClockEditor->Init(&m_fonts[1])))
		{
			delete m_pClockEditor;
			m_pClockEditor = NULL;
		}
		g_bColdBoot = m_pClockEditor != NULL;
	}
	thread = (HANDLE)_beginthreadex(NULL, 0x4000, MonitorThread, this, 4 /* CREATE_SUSPENDED */, NULL);
	if (thread != NULL && thread != INVALID_HANDLE_VALUE)
	{
		SetThreadPriority(thread, -1);
		ResumeThread(thread);
		CloseHandle(thread);
	}
	if (g_pSettings->m_network.m_bEnable)
		StartNetworkThread();

	// The keyboard (with its key texture), and the startup password or
	// passcode.
	IDirect3DTexture8 *key = m_resource.GetTexture("Keyboard");
	if (key != NULL)
		g_textures.Add("Keyboard", key, FALSE);
	CXBFont *font = &m_fonts[4];
	g_virtualKeyboard.Create(font, font, key, 0, 0.0f, 0.0f, 0);
	g_virtualKeyboard.m_pIR = &m_defaultIR;
	m_bPasswordShown = FALSE;
	if (!g_pSettings->m_bUnlocked)
	{
		if (g_pSettings->m_bUsePasscode)
		{
			m_pPassCode = new CPassCode;
			if (m_pPassCode != NULL)
			{
				m_pPassCode->SetCode(g_pSettings->m_strPassword.c_str());
				m_pPassCode->Init(font, &m_fonts[5]);
			}
		}
		else
		{
			g_virtualKeyboard.SetTitle(L"Enter System Password");
			g_virtualKeyboard.Open();
			g_virtualKeyboard.m_bPassword = TRUE;
			m_bPasswordShown = TRUE;
		}
	}

	// Wait for the skin, fading the splash out meanwhile.
	while (!g_skin.m_bLoaded)
	{
		if (fade != 0 && m_pSplash != NULL)
		{
			CD3DLock d3dLock;   // (the skin loads on its thread meanwhile)
			g_pd3dDevice->Clear(0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 0xFF000000, 1.0f, 0);
			m_fSplashAlpha = (float)fade * 0.0125f;
			DrawSplash(m_fSplashAlpha, mode);
			fade--;
			g_pd3dDevice->Swap(0);
		}
		Sleep(10);
	}
	m_skinEvent.OnSkinLoaded();
	g_skin.m_pEventSink = &m_skinEvent;

	// The skin's intro movie (A or B skips it).
	if (skinLoading && g_skin.m_strIntroMovie.size() != 0 && FileExists(g_skin.m_strIntroMovie.c_str()) &&
	    g_pDirectSound != NULL)
	{
		if (m_pSplash != NULL)
		{
			m_pSplash->Release();
			m_pSplash = NULL;
		}
		m_pSplash = NULL;
		CWMVideoPlayer *movie = NULL;
		try
		{
			movie = new CWMVideoPlayer;
			if (movie != NULL)
			{
				movie->SetFullScreen(TRUE);
				movie->m_bModal = FALSE;
				movie->SetLoop(FALSE);
				movie->SetFont(font);
				movie->Open(g_skin.m_strIntroMovie.c_str());
				while (movie->IsOpen())
				{
					g_pd3dDevice->Clear(0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 0xFF000000,
					                    1.0f, 0);
					UpdateGamepads(this);
					int key2 = g_gamepadInput.GetAction();
					if (movie->ProcessInput(&key2, NULL) >= 0)
						movie->Render();
					g_pd3dDevice->Swap(0);
				}
				Sleep(5);
			}
		}
		catch (...)
		{
		}
		delete movie;
	}
	if (!g_pSettings->m_bRunFromDVD)
		DeleteFileA(check.c_str());
	BuildGlobePath();
	if (!g_bConfigLoaded)
		ShowMessage(GetStringA(STR_MSG_BAD_CONFIGFILE), GetString(STR_WARNING), 0);
	else if (!skinOK)
		ShowMessage(GetStringA(STR_MSG_BAD_SKINFILE), GetString(STR_WARNING), 0);
	m_timer.Resume();
	if (g_pSettings->m_prefs.m_nLEDDefault != LED_DEFAULT)
		SetLedPattern(LED_DEFAULT, TRUE);

	// The globe's starting transform, and an ambient light.
	float rotation[16];
	SetIdentity(rotation);
	D3DXMatrixRotationYawPitchRoll(XDK_CAST(D3DXMATRIX *, rotation), 3.1415927f, 1.5707964f, 0.0f);
	SetIdentity(m_globeMatrix);
	BuildWorldMatrix(m_globeMatrix, 0.0f, 0.0f, 48.0f, 1.0f, 1.0f, 1.0f, 1.5707964f, 3.1415927f, 0.0f);
	g_pd3dDevice->SetTransform(D3DTS_WORLD, XDK_CAST(const D3DMATRIX *, m_globeMatrix));
	g_pd3dDevice->SetRenderState(D3DRS_AMBIENT, 0xFF000000);

	// Started by the Live Update installer (launch data with its path):
	// validate this build.
	if (!g_pSettings->m_bRunFromDVD && !g_pSettings->m_bHomeNotOnD && g_pSettings->m_dwLaunchDataType == 4)
	{
		const BYTE *data = g_pSettings->m_launchData;
		if (*(const DWORD *)data == 0x9E115330 && data[4] != 0 && FileExists((const char *)data + 4))
		{
			m_bUpdatePending = TRUE;
			g_bAutoLaunchPending = TRUE;
			ShowMessage(GetStringA(STR_MSG_DASHUPDATE_CHECK), GetString(STR_INFORMATION), 0);
		}
	}

	// (Change: the rest of the splash fade is at the end, once the menu is
	// made and drawn once unseen in the new mode (WarmUpMenu). The original
	// faded the splash out here, then changed the mode on a black screen,
	// and the menu's first frames, which make the menu and fill the font and
	// texture caches, took over a tenth of a second on screen.)
	if (m_pSplash != NULL)
		m_fSplashAlpha = (float)fade * 0.0125f;

	// The display filters.
	if (!defaults && (video.m_bSoften || video.m_nFilterLevel != 5))
	{
		g_pd3dDevice->Clear(0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 0xFF000000, 1.0f, 0);
		if (m_pSplash != NULL)
			DrawSplash(m_fSplashAlpha, mode);   // (change: the splash stays up)
		g_pd3dDevice->Swap(0);
		g_pd3dDevice->SetSoftDisplayFilter(video.m_bSoften);
		g_pd3dDevice->SetFlickerFilter(video.m_nFilterLevel);
		if (!video.m_bSoften)
			g_pd3dDevice->SetRenderState(D3DRS_MULTISAMPLEANTIALIAS, FALSE);
	}

	if (!reset && action == INPUT_BACK)
	{
		g_pd3dDevice->GetViewport((D3DVIEWPORT8 *)&g_pSettings->m_viewport);
	}
	else
	{
		if (reset)
		{
			// The new mode.
			m_d3dpp.BackBufferWidth = m_dwScreenWidth;
			m_d3dpp.BackBufferHeight = m_dwScreenHeight;
			try
			{
				ResetDevice(XDK_CAST(D3DPRESENT_PARAMETERS *, &m_d3dpp));
			}
			catch (...)
			{
			}
			g_pd3dDevice->GetDisplayMode(&mode);
			if (m_pSplash != NULL)
			{
				g_pd3dDevice->Clear(0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 0xFF000000, 1.0f, 0);
				DrawSplash(m_fSplashAlpha, mode);
				g_pd3dDevice->Swap(0);
			}
		}

		// The screen calibration (<data>\videoset.dat), where it fits the
		// display: the corner within 10%, the far corner past 90%.
		std::string path = g_pSettings->m_strDataPath;
		StrAppend(path, "videoset.dat");
		FILE *file = fopen(path.c_str(), "rb");
		if (file != NULL)
		{
			fread(video.m_screenAdjust, sizeof(SScreenAdjust) * SCREEN_MODE_COUNT, 1, file);
			fclose(file);
		}
		float width = 0.0f;
		float height = 0.0f;
		GetDisplaySize(&width, &height, TRUE);
		SScreenAdjust *adjust = g_pSettings->GetScreenAdjust();
		if (adjust != NULL)
		{
			SViewport &viewport = g_pSettings->m_viewport;
			if ((unsigned)adjust->x <= (unsigned)(LONGLONG)(width * 0.1f))
				viewport.X = adjust->x;
			if ((unsigned)adjust->y <= (unsigned)(LONGLONG)(height * 0.1f))
				viewport.Y = adjust->y;
			if ((unsigned)(adjust->x + adjust->width) >= (unsigned)(LONGLONG)(width * 0.9f) &&
			    (unsigned)adjust->width <= (unsigned)(LONGLONG)width)
				viewport.Width = adjust->width;
			if ((unsigned)(adjust->y + adjust->height) >= (unsigned)(LONGLONG)(height * 0.9f) &&
			    (unsigned)adjust->height <= (unsigned)(LONGLONG)height)
				viewport.Height = adjust->height;
			if (adjust->scale > 0.8f)
				g_pSettings->m_fFontScale = adjust->scale;
		}
	}
	g_pSettings->m_nDisplayWidth = m_dwScreenWidth;
	g_pSettings->m_nDisplayHeight = m_dwScreenHeight;

	WarmUpMenu();
	// (Not in the original.) Back from the MS online dashboard (when this is
	// C:\xboxdash.xbe): the Xbox Live screen, on the account it signed in.
	{
		DWORD reason = 0;
		std::string gamertag;
		if (BackFromOnlineDash(&reason, &gamertag))
			OpenXboxLive(this, gamertag.c_str());
	}
	if (m_pSplash != NULL)
	{
		// The rest of the splash fade. (Fix: over at most 8 frames, each
		// one vertical blank. The original went a step a frame, waiting for
		// two blanks and 3 ms more each, so a dash that was ready held the
		// splash for up to 2.6 seconds.)
		int step = (fade + 7) / 8;
		while (fade > 0)
		{
			CD3DLock d3dLock;
			g_pd3dDevice->Clear(0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 0xFF000000, 1.0f, 0);
			m_fSplashAlpha = (float)fade * 0.0125f;
			DrawSplash(m_fSplashAlpha, mode);
			fade -= step;
			g_pd3dDevice->Swap(0);
		}
		m_pSplash->Release();
		m_pSplash = NULL;
	}
	return S_OK;
}

// (Not in the original.) Under the splash, before it fades: the menu made,
// if it's built (as FrameMove would on the first frame), and one frame of
// it drawn but not shown, so the fonts' glyphs and the textures are ready.
void CUnleashX::WarmUpMenu()
{
	CreatePendingMenu();
	CD3DLock d3dLock;
	g_bRenderUnseen = TRUE;
	Render();
	g_bRenderUnseen = FALSE;
	g_pd3dDevice->BlockUntilIdle();
}
