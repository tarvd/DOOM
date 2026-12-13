// Emacs style mode select   -*- C++ -*- 
//-----------------------------------------------------------------------------
//
// $Id:$
//
// Copyright (C) 1993-1996 by id Software, Inc.
//
// This source is available for distribution and/or modification
// only under the terms of the DOOM Source Code License as
// published by id Software. All rights reserved.
//
// The source is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// FITNESS FOR A PARTICULAR PURPOSE. See the DOOM Source Code License
// for more details.
//
// $Log:$
//
// DESCRIPTION:
//	DOOM graphics stuff for X11, UNIX.
//
//-----------------------------------------------------------------------------

static const char
rcsid[] = "$Id: i_x.c,v 1.6 1997/02/03 22:45:10 b1 Exp $";

#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <signal.h>

#include "i_sdl.h"

#include "doomstat.h"
#include "i_system.h"
#include "v_video.h"
#include "m_argv.h"
#include "d_main.h"

#include "doomdef.h"


extern int	usemouse;

static SDL_Window*	window;
static SDL_Renderer*	renderer;
static SDL_Texture*	texture;

static unsigned int	framebuffer32[SCREENWIDTH*SCREENHEIGHT];
static unsigned int	palette32[256];

static int		scale = 3;
static boolean		fullscreen = false;
static boolean		aspect = false;
static boolean		vsync = true;
static boolean		grabMouse = false;

static int		mousebuttons;
static boolean		keyheld[256];
static boolean		hasfocus = true;


static int xlatekey (SDL_Keycode sym)
{
    switch (sym)
    {
      case SDLK_LEFT:		return KEY_LEFTARROW;
      case SDLK_RIGHT:		return KEY_RIGHTARROW;
      case SDLK_DOWN:		return KEY_DOWNARROW;
      case SDLK_UP:		return KEY_UPARROW;
      case SDLK_ESCAPE:		return KEY_ESCAPE;
      case SDLK_RETURN:
      case SDLK_KP_ENTER:	return KEY_ENTER;
      case SDLK_TAB:		return KEY_TAB;
      case SDLK_F1:		return KEY_F1;
      case SDLK_F2:		return KEY_F2;
      case SDLK_F3:		return KEY_F3;
      case SDLK_F4:		return KEY_F4;
      case SDLK_F5:		return KEY_F5;
      case SDLK_F6:		return KEY_F6;
      case SDLK_F7:		return KEY_F7;
      case SDLK_F8:		return KEY_F8;
      case SDLK_F9:		return KEY_F9;
      case SDLK_F10:		return KEY_F10;
      case SDLK_F11:		return KEY_F11;
      case SDLK_F12:		return KEY_F12;

      case SDLK_BACKSPACE:
      case SDLK_DELETE:		return KEY_BACKSPACE;

      case SDLK_PAUSE:		return KEY_PAUSE;

      case SDLK_KP_EQUALS:
      case SDLK_EQUALS:		return KEY_EQUALS;

      case SDLK_KP_MINUS:
      case SDLK_MINUS:		return KEY_MINUS;

      case SDLK_LSHIFT:
      case SDLK_RSHIFT:		return KEY_RSHIFT;

      case SDLK_LCTRL:
      case SDLK_RCTRL:		return KEY_RCTRL;

      case SDLK_LALT:
      case SDLK_RALT:		return KEY_RALT;

      default:
	if (sym >= SDLK_SPACE && sym <= SDLK_z)
	    return (int) sym;
	return 0;
    }
}


void I_ShutdownGraphics(void)
{
    if (texture)
    {
	SDL_DestroyTexture (texture);
	texture = NULL;
    }
    if (renderer)
    {
	SDL_DestroyRenderer (renderer);
	renderer = NULL;
    }
    if (window)
    {
	SDL_SetRelativeMouseMode (SDL_FALSE);
	SDL_DestroyWindow (window);
	window = NULL;
    }
}


//
// I_StartFrame
//
void I_StartFrame (void)
{
    // er?
}


static void ReleaseInput (void)
{
    event_t	event;
    int		key;

    for (key=0 ; key<256 ; key++)
    {
	if (keyheld[key])
	{
	    keyheld[key] = false;
	    event.type = ev_keyup;
	    event.data1 = key;
	    D_PostEvent (&event);
	}
    }

    if (mousebuttons)
    {
	mousebuttons = 0;
	event.type = ev_mouse;
	event.data1 = event.data2 = event.data3 = 0;
	D_PostEvent (&event);
    }
}


//
// I_StartTic
//
void I_StartTic (void)
{
    SDL_Event	sev;
    event_t	event;
    int		key;
    int		bit;

    if (!window)
	return;

    while (SDL_PollEvent (&sev))
    {
	switch (sev.type)
	{
	  case SDL_QUIT:
	    I_Quit ();
	    break;

	  case SDL_KEYDOWN:
	    if (sev.key.repeat)
		break;
	    key = xlatekey (sev.key.keysym.sym);
	    if (key)
	    {
		keyheld[key] = true;
		event.type = ev_keydown;
		event.data1 = key;
		D_PostEvent (&event);
	    }
	    break;

	  case SDL_KEYUP:
	    key = xlatekey (sev.key.keysym.sym);
	    if (key)
	    {
		keyheld[key] = false;
		event.type = ev_keyup;
		event.data1 = key;
		D_PostEvent (&event);
	    }
	    break;

	  case SDL_WINDOWEVENT:
	    if (sev.window.event == SDL_WINDOWEVENT_FOCUS_LOST)
	    {
		hasfocus = false;
		ReleaseInput ();
		if (grabMouse)
		    SDL_SetRelativeMouseMode (SDL_FALSE);
	    }
	    else if (sev.window.event == SDL_WINDOWEVENT_FOCUS_GAINED)
	    {
		hasfocus = true;
		if (grabMouse)
		    SDL_SetRelativeMouseMode (SDL_TRUE);
	    }
	    break;

	  case SDL_MOUSEBUTTONDOWN:
	  case SDL_MOUSEBUTTONUP:
	    if (!grabMouse || !hasfocus)
		break;
	    if (sev.button.button == SDL_BUTTON_LEFT)
		bit = 1;
	    else if (sev.button.button == SDL_BUTTON_MIDDLE)
		bit = 2;
	    else if (sev.button.button == SDL_BUTTON_RIGHT)
		bit = 4;
	    else
		break;
	    if (sev.type == SDL_MOUSEBUTTONDOWN)
		mousebuttons |= bit;
	    else
		mousebuttons &= ~bit;
	    event.type = ev_mouse;
	    event.data1 = mousebuttons;
	    event.data2 = event.data3 = 0;
	    D_PostEvent (&event);
	    break;

	  case SDL_MOUSEMOTION:
	    if (!grabMouse || !hasfocus)
		break;
	    event.type = ev_mouse;
	    event.data1 = mousebuttons;
	    event.data2 = sev.motion.xrel << 2;
	    event.data3 = -sev.motion.yrel << 2;
	    if (event.data2 || event.data3)
		D_PostEvent (&event);
	    break;

	  default:
	    break;
	}
    }
}


//
// I_UpdateNoBlit
//
void I_UpdateNoBlit (void)
{
    // what is this?
}


//
// I_FinishUpdate
//
void I_FinishUpdate (void)
{
    static int	lasttic;
    static int	dumpframe = -2;
    static int	framecount = 0;
    int		tics;
    int		i;
    byte*	src;

    // draws little dots on the bottom of the screen
    if (devparm)
    {
	i = I_GetTime();
	tics = i - lasttic;
	lasttic = i;
	if (tics > 20) tics = 20;

	for (i=0 ; i<tics*2 ; i+=2)
	    screens[0][ (SCREENHEIGHT-1)*SCREENWIDTH + i] = 0xff;
	for ( ; i<20*2 ; i+=2)
	    screens[0][ (SCREENHEIGHT-1)*SCREENWIDTH + i] = 0x0;
    }

    src = screens[0];
    for (i=0 ; i<SCREENWIDTH*SCREENHEIGHT ; i++)
	framebuffer32[i] = palette32[src[i]];

    if (dumpframe == -2)
    {
	char* e = getenv ("DOOM_DUMP_FRAME");
	dumpframe = e ? atoi (e) : -1;
    }
    if (dumpframe >= 0 && framecount++ == dumpframe)
    {
	FILE* f = fopen ("doomframe.ppm", "wb");
	if (f)
	{
	    fprintf (f, "P6\n%d %d\n255\n", SCREENWIDTH, SCREENHEIGHT);
	    for (i=0 ; i<SCREENWIDTH*SCREENHEIGHT ; i++)
	    {
		fputc ((framebuffer32[i] >> 16) & 0xff, f);
		fputc ((framebuffer32[i] >> 8) & 0xff, f);
		fputc (framebuffer32[i] & 0xff, f);
	    }
	    fclose (f);
	    fprintf (stderr, "wrote doomframe.ppm (frame %d)\n", dumpframe);
	}
    }

    SDL_UpdateTexture (texture, NULL, framebuffer32, SCREENWIDTH*4);
    SDL_RenderClear (renderer);
    SDL_RenderCopy (renderer, texture, NULL, NULL);
    SDL_RenderPresent (renderer);
}


//
// I_ReadScreen
//
void I_ReadScreen (byte* scr)
{
    memcpy (scr, screens[0], SCREENWIDTH*SCREENHEIGHT);
}


//
// I_SetPalette
//
void I_SetPalette (byte* palette)
{
    int		i;
    int		r, g, b;

    for (i=0 ; i<256 ; i++)
    {
	r = gammatable[usegamma][*palette++];
	g = gammatable[usegamma][*palette++];
	b = gammatable[usegamma][*palette++];
	palette32[i] = 0xff000000u | (r << 16) | (g << 8) | b;
    }
}


void I_InitGraphics(void)
{
    static int	firsttime = 1;
    Uint32	flags;
    int		logicalh;

    if (!firsttime)
	return;
    firsttime = 0;

    signal(SIGINT, (void (*)(int)) I_Quit);

    if (M_CheckParm("-2"))
	scale = 2;
    if (M_CheckParm("-3"))
	scale = 3;
    if (M_CheckParm("-4"))
	scale = 4;
    fullscreen = !!M_CheckParm("-fullscreen");
    aspect = !!M_CheckParm("-aspect");
    vsync = !M_CheckParm("-novsync");
    grabMouse = usemouse && !M_CheckParm("-nomouse");

    I_SDLInit (SDL_INIT_VIDEO);

    logicalh = aspect ? 240 : SCREENHEIGHT;

    flags = SDL_WINDOW_SHOWN;
    if (fullscreen)
	flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;

    window = SDL_CreateWindow ("DOOM",
			       SDL_WINDOWPOS_CENTERED,
			       SDL_WINDOWPOS_CENTERED,
			       SCREENWIDTH*scale, logicalh*scale,
			       flags);
    if (!window)
	I_Error ("SDL_CreateWindow failed: %s", SDL_GetError ());

    renderer = SDL_CreateRenderer (window, -1,
				   vsync ? SDL_RENDERER_PRESENTVSYNC : 0);
    if (!renderer)
	I_Error ("SDL_CreateRenderer failed: %s", SDL_GetError ());

    SDL_SetHint (SDL_HINT_RENDER_SCALE_QUALITY, "nearest");
    SDL_RenderSetLogicalSize (renderer, SCREENWIDTH, logicalh);

    texture = SDL_CreateTexture (renderer,
				 SDL_PIXELFORMAT_ARGB8888,
				 SDL_TEXTUREACCESS_STREAMING,
				 SCREENWIDTH, SCREENHEIGHT);
    if (!texture)
	I_Error ("SDL_CreateTexture failed: %s", SDL_GetError ());

    if (grabMouse)
	SDL_SetRelativeMouseMode (SDL_TRUE);

    screens[0] = (unsigned char *) malloc (SCREENWIDTH * SCREENHEIGHT);
    memset (screens[0], 0, SCREENWIDTH * SCREENHEIGHT);
}
