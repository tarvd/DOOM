#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#include "i_sdl.h"
#include <SDL_mixer.h>

#include "doomtype.h"
#include "i_sound.h"
#include "i_winmidi.h"


static int		music_ok;
static Mix_Music*	music;
static unsigned char*	midi_data;
static int		music_volume = 15;
static int		native_midi;


// Growable byte buffer for the MIDI output
typedef struct
{
    unsigned char*	data;
    int			len;
    int			cap;
} membuf_t;

static void Buf_Put (membuf_t* b, int byte)
{
    if (b->len == b->cap)
    {
	b->cap = b->cap ? b->cap * 2 : 4096;
	b->data = realloc (b->data, b->cap);
    }
    b->data[b->len++] = (unsigned char) byte;
}

// MIDI variable-length number
static void Buf_PutVarLen (membuf_t* b, unsigned int value)
{
    unsigned char	bytes[5];
    int			n = 0;

    do
    {
	bytes[n++] = value & 0x7f;
	value >>= 7;
    } while (value);

    while (n > 1)
	Buf_Put (b, bytes[--n] | 0x80);
    Buf_Put (b, bytes[0]);
}

// MUS controller number to MIDI controller number
static const unsigned char mus_ctrl_to_midi[10] =
{
    0x00,	// program change
    0x00,	// bank select
    0x01,	// modulation
    0x07,	// volume
    0x0a,	// pan
    0x0b,	// expression
    0x5b,	// reverb depth
    0x5d,	// chorus depth
    0x40,	// sustain pedal
    0x43	// soft pedal
};

// MUS system event to MIDI channel mode message
static const unsigned char mus_sys_to_midi[15] =
{
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0x78,	// all sounds off
    0x7b,	// all notes off
    0x7e,	// mono
    0x7f,	// poly
    0x79	// reset all controllers
};

// MUS percussion channel 15 to MIDI percussion channel 9
static int MidiChannel (int mus_channel)
{
    if (mus_channel == 15)
	return 9;
    if (mus_channel >= 9)
	return mus_channel + 1;
    return mus_channel;
}

// Little-endian 16-bit value
static int ReadU16 (const unsigned char* p)
{
    return p[0] | (p[1] << 8);
}

// Converts a MUS lump to a one-track MIDI file
static unsigned char* MusToMidi (const unsigned char* mus, int mus_len,
				 int* midi_len)
{
    membuf_t		track = { NULL, 0, 0 };
    membuf_t		file = { NULL, 0, 0 };
    const unsigned char* p;
    const unsigned char* end;
    unsigned int	delta = 0;
    int			last_volume[16];
    int			channel_used[16];
    int			i;

    if (mus_len < 16 || memcmp (mus, "MUS\x1a", 4) != 0)
	return NULL;
    if (ReadU16 (mus + 6) > mus_len)
	return NULL;

    p = mus + ReadU16 (mus + 6);
    end = p + ReadU16 (mus + 4);
    if (end > mus + mus_len)
	end = mus + mus_len;

    for (i = 0; i < 16; i++)
    {
	last_volume[i] = 127;
	channel_used[i] = 0;
    }

    // Tempo for 140 ticks per second to match MUS timing
    Buf_PutVarLen (&track, 0);
    Buf_Put (&track, 0xff); Buf_Put (&track, 0x51); Buf_Put (&track, 3);
    Buf_Put (&track, 0x07); Buf_Put (&track, 0xa1); Buf_Put (&track, 0x20);

    while (p < end)
    {
	int	event = *p++;
	int	type = (event >> 4) & 7;
	int	mus_ch = event & 15;
	int	ch = MidiChannel (mus_ch);
	int	a, b;

	if (type == 6)
	    break;

	// Silences each channel on first use
	if (!channel_used[mus_ch] && type != 5 && type != 7)
	{
	    channel_used[mus_ch] = 1;
	    Buf_PutVarLen (&track, delta); delta = 0;
	    Buf_Put (&track, 0xb0 | ch); Buf_Put (&track, 0x7b);
	    Buf_Put (&track, 0);
	}

	switch (type)
	{
	  case 0:	// release note
	    if (p >= end) goto done;
	    a = *p++ & 0x7f;
	    Buf_PutVarLen (&track, delta); delta = 0;
	    Buf_Put (&track, 0x80 | ch); Buf_Put (&track, a);
	    Buf_Put (&track, 0);
	    break;

	  case 1:	// play note
	    if (p >= end) goto done;
	    a = *p++;
	    if (a & 0x80)
	    {
		if (p >= end) goto done;
		last_volume[mus_ch] = *p++ & 0x7f;
	    }
	    Buf_PutVarLen (&track, delta); delta = 0;
	    Buf_Put (&track, 0x90 | ch); Buf_Put (&track, a & 0x7f);
	    Buf_Put (&track, last_volume[mus_ch]);
	    break;

	  case 2:	// pitch wheel
	    if (p >= end) goto done;
	    a = *p++ * 64;	// 8-bit bend to 14-bit MIDI bend
	    Buf_PutVarLen (&track, delta); delta = 0;
	    Buf_Put (&track, 0xe0 | ch); Buf_Put (&track, a & 0x7f);
	    Buf_Put (&track, (a >> 7) & 0x7f);
	    break;

	  case 3:	// system event
	    if (p >= end) goto done;
	    a = *p++ & 0x7f;
	    if (a >= 10 && a <= 14)
	    {
		Buf_PutVarLen (&track, delta); delta = 0;
		Buf_Put (&track, 0xb0 | ch); Buf_Put (&track, mus_sys_to_midi[a]);
		Buf_Put (&track, 0);
	    }
	    break;

	  case 4:	// controller change
	    if (p + 1 >= end) goto done;
	    a = *p++ & 0x7f;
	    b = *p++;
	    if (b > 127)
		b = 127;
	    if (a == 0)
	    {
		Buf_PutVarLen (&track, delta); delta = 0;
		Buf_Put (&track, 0xc0 | ch); Buf_Put (&track, b);
	    }
	    else if (a <= 9)
	    {
		Buf_PutVarLen (&track, delta); delta = 0;
		Buf_Put (&track, 0xb0 | ch); Buf_Put (&track, mus_ctrl_to_midi[a]);
		Buf_Put (&track, b);
	    }
	    break;

	  case 5:	// end of measure
	  default:
	    break;
	}

	// Delay after the event
	if (event & 0x80)
	{
	    unsigned int	time = 0;
	    int			byte;

	    do
	    {
		if (p >= end) goto done;
		byte = *p++;
		time = (time << 7) | (byte & 0x7f);
	    } while (byte & 0x80);
	    delta += time;
	}
    }

  done:
    Buf_PutVarLen (&track, delta);
    Buf_Put (&track, 0xff); Buf_Put (&track, 0x2f); Buf_Put (&track, 0);

    {
	// MIDI header with 70 ticks per quarter note
	static const unsigned char header[14] =
	{ 'M','T','h','d', 0,0,0,6, 0,0, 0,1, 0,70 };

	for (i = 0; i < 14; i++)
	    Buf_Put (&file, header[i]);
    }
    Buf_Put (&file, 'M'); Buf_Put (&file, 'T');
    Buf_Put (&file, 'r'); Buf_Put (&file, 'k');
    Buf_Put (&file, (track.len >> 24) & 0xff);
    Buf_Put (&file, (track.len >> 16) & 0xff);
    Buf_Put (&file, (track.len >> 8) & 0xff);
    Buf_Put (&file, track.len & 0xff);
    for (i = 0; i < track.len; i++)
	Buf_Put (&file, track.data[i]);

    free (track.data);
    *midi_len = file.len;
    return file.data;
}


void I_InitMusic (void)
{
    if (!getenv ("SDL_SOUNDFONTS"))
    {
	if (I_WinMidiInit ())
	{
	    music_ok = 1;
	    native_midi = 1;
	    I_WinMidiSetVolume (music_volume * 127 / 15);
	    fprintf (stderr, "I_InitMusic: music ready (Windows MIDI synthesizer)\n");
	}
	return;
    }

    I_SDLInit (SDL_INIT_AUDIO);
    if (Mix_OpenAudio (44100, MIX_DEFAULT_FORMAT, 2, 2048) < 0)
    {
	fprintf (stderr, "I_InitMusic: could not open music output: %s\n",
		 Mix_GetError ());
	return;
    }
    music_ok = 1;

    Mix_VolumeMusic (music_volume * MIX_MAX_VOLUME / 15);
    fprintf (stderr, "I_InitMusic: music ready (FluidSynth, SDL_SOUNDFONTS)\n");
}

void I_ShutdownMusic (void)
{
    if (!music_ok)
	return;
    I_UnRegisterSong (1);
    if (native_midi)
	I_WinMidiShutdown ();
    else
	Mix_CloseAudio ();
    music_ok = 0;
    native_midi = 0;
}

// Menu volume from 0 to 15
void I_SetMusicVolume (int volume)
{
    if (volume < 0)
	volume = 0;
    if (volume > 15)
	volume = 15;
    music_volume = volume;
    if (!music_ok)
	return;
    if (native_midi)
	I_WinMidiSetVolume (volume * 127 / 15);
    else
	Mix_VolumeMusic (volume * MIX_MAX_VOLUME / 15);
}

// Always handle 1 for the single current song
int I_RegisterSong (void* data, int length)
{
    const unsigned char*	lump = data;
    int				len;

    I_UnRegisterSong (1);
    if (!music_ok || !data)
	return 1;

    if (length < 4)
    {
	fprintf (stderr, "I_RegisterSong: music lump too short\n");
	return 1;
    }

    if (memcmp (lump, "MUS\x1a", 4) == 0)
    {
	midi_data = MusToMidi (lump, length, &len);
    }
    else if (memcmp (lump, "MThd", 4) == 0)
    {
	len = length;
	midi_data = malloc (len);
	memcpy (midi_data, lump, len);
    }
    else
    {
	fprintf (stderr, "I_RegisterSong: unknown music format\n");
	return 1;
    }

    if (!midi_data)
    {
	fprintf (stderr, "I_RegisterSong: bad MUS data\n");
	return 1;
    }

    if (native_midi)
    {
	if (!I_WinMidiLoad (midi_data, len))
	    fprintf (stderr, "I_RegisterSong: can't read the MIDI data\n");
	free (midi_data);
	midi_data = NULL;
	return 1;
    }

    music = Mix_LoadMUS_RW (SDL_RWFromConstMem (midi_data, len), 1);
    if (!music)
    {
	fprintf (stderr, "I_RegisterSong: %s\n", Mix_GetError ());
	free (midi_data);
	midi_data = NULL;
    }
    return 1;
}

void I_UnRegisterSong (int handle)
{
    (void) handle;
    if (native_midi)
	I_WinMidiUnload ();
    if (music)
    {
	Mix_HaltMusic ();
	Mix_FreeMusic (music);
	music = NULL;
    }
    free (midi_data);
    midi_data = NULL;
}

void I_PlaySong (int handle, int looping)
{
    (void) handle;
    if (native_midi)
	I_WinMidiPlay (looping);
    else if (music)
	Mix_PlayMusic (music, looping ? -1 : 1);
}

void I_StopSong (int handle)
{
    (void) handle;
    if (native_midi)
	I_WinMidiStop ();
    else if (music_ok)
	Mix_HaltMusic ();
}

void I_PauseSong (int handle)
{
    (void) handle;
    if (native_midi)
	I_WinMidiPause ();
    else if (music_ok)
	Mix_PauseMusic ();
}

void I_ResumeSong (int handle)
{
    (void) handle;
    if (native_midi)
	I_WinMidiResume ();
    else if (music_ok)
	Mix_ResumeMusic ();
}

int I_QrySongPlaying (int handle)
{
    (void) handle;
    if (native_midi)
	return I_WinMidiPlaying ();
    return music_ok && Mix_PlayingMusic ();
}
