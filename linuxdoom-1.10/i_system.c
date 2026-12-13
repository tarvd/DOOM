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
//
//-----------------------------------------------------------------------------

static const char
rcsid[] = "$Id: m_bbox.c,v 1.1 1997/02/03 22:45:10 b1 Exp $";

#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <stdarg.h>

#include "i_sdl.h"

#include "doomdef.h"
#include "m_misc.h"
#include "i_video.h"
#include "i_sound.h"

#include "d_net.h"
#include "g_game.h"

#include "i_system.h"


int	mb_used = 6;


void
I_Tactile
( int	on,
  int	off,
  int	total )
{
  // UNUSED.
  on = off = total = 0;
}

ticcmd_t	emptycmd;
ticcmd_t*	I_BaseTiccmd(void)
{
    return &emptycmd;
}


int  I_GetHeapSize (void)
{
    return mb_used*1024*1024;
}

byte* I_ZoneBase (int*	size)
{
    *size = mb_used*1024*1024;
    return (byte *) malloc (*size);
}



//
// I_GetTime
//
int  I_GetTime (void)
{
    static Uint32	basetime = 0;
    Uint32		now;

    now = SDL_GetTicks ();
    if (!basetime)
	basetime = now;
    return (int) (((now - basetime) * (Uint64) TICRATE) / 1000);
}



void I_SDLInit (Uint32 flags)
{
    static int	ready = 0;

    if (!ready)
    {
	SDL_SetMainReady ();
	ready = 1;
    }

    if (SDL_InitSubSystem (flags) != 0)
	I_Error ("SDL_InitSubSystem failed: %s", SDL_GetError ());
}


//
// I_Init
//
void I_Init (void)
{
    I_InitSound();
    I_InitMusic();
    //  I_InitGraphics();
}

//
// I_Quit
//
void I_Quit (void)
{
    D_QuitNetGame ();
    I_ShutdownSound();
    I_ShutdownMusic();
    M_SaveDefaults ();
    I_ShutdownGraphics();
    exit(0);
}

void I_Sleep (int ms)
{
    SDL_Delay (ms);
}

void I_WaitVBL(int count)
{
    Uint32	end = SDL_GetTicks () + count * (1000/70);

    while ((Sint32) (end - SDL_GetTicks ()) > 0)
    {
	I_UpdateSound ();
	I_SubmitSound ();
	SDL_Delay (5);
    }
}

void I_BeginRead(void)
{
}

void I_EndRead(void)
{
}

byte*	I_AllocLow(int length)
{
    byte*	mem;

    mem = (byte *)malloc (length);
    memset (mem,0,length);
    return mem;
}


//
// I_Error
//
extern boolean demorecording;

void I_Error (char *error, ...)
{
    va_list	argptr;
    char	message[512];

    // Message first.
    va_start (argptr,error);
    vsnprintf (message, sizeof(message), error, argptr);
    va_end (argptr);

    fprintf (stderr, "Error: %s\n", message);
    fflush( stderr );

    SDL_ShowSimpleMessageBox (SDL_MESSAGEBOX_ERROR, "DOOM", message, NULL);

    // Shutdown. Here might be other errors.
    if (demorecording)
	G_CheckDemoStatus();

    D_QuitNetGame ();
    I_ShutdownGraphics();

    exit(-1);
}
