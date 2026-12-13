#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <windows.h>
#include <mmsystem.h>

#include "i_sdl.h"
#include "i_winmidi.h"


typedef struct
{
    Uint64	time;
    Uint32	msg;
} midievent_t;

typedef struct
{
    Uint32	tick;
    Uint32	order;
    Uint32	value;
    int		tempo;
} rawevent_t;

typedef struct
{
    rawevent_t*	list;
    int		count;
    int		cap;
    int		failed;
} rawlist_t;


static HMIDIOUT		midi_out;
static SDL_mutex*	lock;
static SDL_Thread*	thread;
static int		quit;

static midievent_t*	events;
static int		numevents;
static Uint64		song_length;
static int		next_event;
static Uint64		song_counter;
static int		playing;
static int		paused;
static int		looping;

static int		volume = 127;
static int		channel_volume[16];


static Uint32 ReadBE32 (const unsigned char* p)
{
    return ((Uint32) p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3];
}

static int ReadVarLen (const unsigned char* data, int* pos, int end,
		       Uint32* value)
{
    int		i;
    int		byte;

    *value = 0;
    for (i = 0; i < 4; i++)
    {
	if (*pos >= end)
	    return 0;
	byte = data[(*pos)++];
	*value = (*value << 7) | (byte & 0x7f);
	if (!(byte & 0x80))
	    return 1;
    }
    return 0;
}

static void AddRaw (rawlist_t* raw, Uint32 tick, Uint32 value, int tempo)
{
    if (raw->count == raw->cap)
    {
	rawevent_t*	grown;

	raw->cap = raw->cap ? raw->cap * 2 : 1024;
	grown = realloc (raw->list, raw->cap * sizeof(*grown));
	if (!grown)
	{
	    raw->failed = 1;
	    return;
	}
	raw->list = grown;
    }
    raw->list[raw->count].tick = tick;
    raw->list[raw->count].order = raw->count;
    raw->list[raw->count].value = value;
    raw->list[raw->count].tempo = tempo;
    raw->count++;
}

static int CompareRaw (const void* a, const void* b)
{
    const rawevent_t*	x = a;
    const rawevent_t*	y = b;

    if (x->tick != y->tick)
	return x->tick < y->tick ? -1 : 1;
    return x->order < y->order ? -1 : x->order > y->order;
}

static Uint32 ReadTrack (const unsigned char* data, int p, int end,
			 int use_tempo, rawlist_t* raw)
{
    Uint32	tick = 0;
    int		running = 0;

    while (p < end && !raw->failed)
    {
	Uint32	delta;
	Uint32	len;
	int	status;

	if (!ReadVarLen (data, &p, end, &delta) || p >= end)
	    break;
	tick += delta;

	if (data[p] & 0x80)
	    status = data[p++];
	else if (running)
	    status = running;
	else
	    break;

	if (status == 0xff)
	{
	    int		type;

	    if (p >= end)
		break;
	    type = data[p++];
	    if (!ReadVarLen (data, &p, end, &len) || len > (Uint32) (end - p))
		break;
	    if (type == 0x51 && len == 3 && use_tempo)
		AddRaw (raw, tick, (data[p] << 16) | (data[p+1] << 8) | data[p+2], 1);
	    p += len;
	    if (type == 0x2f)
		break;
	}
	else if (status == 0xf0 || status == 0xf7)
	{
	    if (!ReadVarLen (data, &p, end, &len) || len > (Uint32) (end - p))
		break;
	    p += len;
	}
	else if (status > 0xf0)
	{
	    break;
	}
	else
	{
	    int		n = ((status & 0xe0) == 0xc0) ? 1 : 2;
	    Uint32	msg = status;

	    if (p + n > end)
		break;
	    running = status;
	    msg |= (data[p] & 0x7f) << 8;
	    if (n == 2)
		msg |= (data[p+1] & 0x7f) << 16;
	    p += n;
	    AddRaw (raw, tick, msg, 0);
	}
    }
    return tick;
}

static int ParseMidi (const unsigned char* data, int length,
		      midievent_t** out, int* outcount, Uint64* outlength)
{
    rawlist_t	raw = { NULL, 0, 0, 0 };
    midievent_t* ev;
    int		tracks;
    int		division;
    int		smpte = 0;
    int		pos;
    int		t;
    int		i;
    int		n;
    Uint32	endtick = 0;
    Uint32	tempo;
    Uint32	base_tick = 0;
    Uint64	base_time = 0;

    if (length < 14 || memcmp (data, "MThd", 4) != 0
	|| ReadBE32 (data + 4) < 6 || ReadBE32 (data + 4) > (Uint32) length - 8)
	return 0;
    tracks = (data[10] << 8) | data[11];
    division = (data[12] << 8) | data[13];
    if (division & 0x8000)
    {
	smpte = 1;
	division = -(signed char) data[12] * data[13];
    }
    if (division <= 0)
	return 0;
    tempo = smpte ? 1000000 : 500000;

    pos = 8 + ReadBE32 (data + 4);
    for (t = 0; t < tracks && pos + 8 <= length && !raw.failed; )
    {
	Uint32	chunklen = ReadBE32 (data + pos + 4);
	int	start = pos + 8;
	int	end;
	Uint32	tick;

	if (chunklen > (Uint32) (length - start))
	    chunklen = length - start;
	end = start + chunklen;
	if (memcmp (data + pos, "MTrk", 4) == 0)
	{
	    tick = ReadTrack (data, start, end, !smpte, &raw);
	    if (tick > endtick)
		endtick = tick;
	    t++;
	}
	pos = end;
    }

    if (raw.failed)
    {
	free (raw.list);
	return 0;
    }

    qsort (raw.list, raw.count, sizeof(*raw.list), CompareRaw);

    ev = malloc ((raw.count + 1) * sizeof(*ev));
    if (!ev)
    {
	free (raw.list);
	return 0;
    }

    n = 0;
    for (i = 0; i < raw.count; i++)
    {
	rawevent_t*	r = &raw.list[i];
	Uint64		time = base_time
			     + (Uint64) (r->tick - base_tick) * tempo / division;

	if (r->tempo)
	{
	    if (r->value)
	    {
		base_time = time;
		base_tick = r->tick;
		tempo = r->value;
	    }
	}
	else
	{
	    ev[n].time = time;
	    ev[n].msg = r->value;
	    n++;
	}
    }

    *outlength = base_time + (Uint64) (endtick - base_tick) * tempo / division;
    *out = ev;
    *outcount = n;
    free (raw.list);
    return 1;
}


static void SendController (int channel, int controller, int value)
{
    midiOutShortMsg (midi_out, 0xb0 | channel | (controller << 8)
		     | (value << 16));
}

static void SendChannelVolume (int channel)
{
    SendController (channel, 0x07, channel_volume[channel] * volume / 127);
}

static void SendEvent (Uint32 msg)
{
    int		channel = msg & 15;

    if ((msg & 0xf0) == 0xb0 && ((msg >> 8) & 0x7f) == 0x07)
    {
	channel_volume[channel] = (msg >> 16) & 0x7f;
	SendChannelVolume (channel);
    }
    else
    {
	midiOutShortMsg (midi_out, msg);
    }
}

static void SoundsOff (void)
{
    int		channel;

    for (channel = 0; channel < 16; channel++)
    {
	SendController (channel, 0x40, 0);
	SendController (channel, 0x78, 0);
    }
}

static void ResetChannels (void)
{
    int		channel;

    for (channel = 0; channel < 16; channel++)
    {
	SendController (channel, 0x78, 0);
	SendController (channel, 0x79, 0);
	channel_volume[channel] = 100;
	SendChannelVolume (channel);
    }
}

static int PlayerThread (void* unused)
{
    Uint64	last = SDL_GetPerformanceCounter ();
    Uint64	freq = SDL_GetPerformanceFrequency ();

    (void) unused;
    SDL_LockMutex (lock);
    while (!quit)
    {
	Uint64	now = SDL_GetPerformanceCounter ();

	if (playing && !paused)
	{
	    Uint64	song_time;

	    song_counter += now - last;
	    song_time = song_counter * 1000000 / freq;

	    while (next_event < numevents
		   && events[next_event].time <= song_time)
		SendEvent (events[next_event++].msg);

	    if (next_event >= numevents && song_time >= song_length)
	    {
		SoundsOff ();
		if (looping && song_length > 0)
		{
		    next_event = 0;
		    song_counter = 0;
		}
		else
		{
		    playing = 0;
		}
	    }
	}
	last = now;

	SDL_UnlockMutex (lock);
	SDL_Delay (1);
	SDL_LockMutex (lock);
    }
    SDL_UnlockMutex (lock);
    return 0;
}


int I_WinMidiInit (void)
{
    if (midiOutOpen (&midi_out, MIDI_MAPPER, 0, 0, CALLBACK_NULL)
	!= MMSYSERR_NOERROR)
    {
	fprintf (stderr, "I_WinMidiInit: could not open the MIDI output\n");
	return 0;
    }

    lock = SDL_CreateMutex ();
    if (lock)
	thread = SDL_CreateThread (PlayerThread, "music", NULL);
    if (!thread)
    {
	fprintf (stderr, "I_WinMidiInit: %s\n", SDL_GetError ());
	if (lock)
	    SDL_DestroyMutex (lock);
	lock = NULL;
	midiOutClose (midi_out);
	return 0;
    }

    ResetChannels ();
    return 1;
}

void I_WinMidiShutdown (void)
{
    if (!thread)
	return;

    SDL_LockMutex (lock);
    quit = 1;
    SDL_UnlockMutex (lock);
    SDL_WaitThread (thread, NULL);
    thread = NULL;

    I_WinMidiUnload ();
    midiOutReset (midi_out);
    midiOutClose (midi_out);
    SDL_DestroyMutex (lock);
    lock = NULL;
}

int I_WinMidiLoad (const unsigned char* data, int length)
{
    midievent_t*	ev;
    int			count;
    Uint64		len;

    I_WinMidiUnload ();
    if (!thread || !ParseMidi (data, length, &ev, &count, &len))
	return 0;

    SDL_LockMutex (lock);
    events = ev;
    numevents = count;
    song_length = len;
    SDL_UnlockMutex (lock);
    return 1;
}

void I_WinMidiUnload (void)
{
    if (!thread)
	return;

    SDL_LockMutex (lock);
    if (playing)
	SoundsOff ();
    playing = 0;
    paused = 0;
    free (events);
    events = NULL;
    numevents = 0;
    song_length = 0;
    SDL_UnlockMutex (lock);
}

void I_WinMidiPlay (int loop)
{
    if (!thread)
	return;

    SDL_LockMutex (lock);
    if (events)
    {
	ResetChannels ();
	next_event = 0;
	song_counter = 0;
	looping = loop;
	paused = 0;
	playing = 1;
    }
    SDL_UnlockMutex (lock);
}

void I_WinMidiStop (void)
{
    if (!thread)
	return;

    SDL_LockMutex (lock);
    if (playing)
	SoundsOff ();
    playing = 0;
    paused = 0;
    SDL_UnlockMutex (lock);
}

void I_WinMidiPause (void)
{
    if (!thread)
	return;

    SDL_LockMutex (lock);
    if (playing && !paused)
    {
	paused = 1;
	SoundsOff ();
    }
    SDL_UnlockMutex (lock);
}

void I_WinMidiResume (void)
{
    if (!thread)
	return;

    SDL_LockMutex (lock);
    paused = 0;
    SDL_UnlockMutex (lock);
}

int I_WinMidiPlaying (void)
{
    int		result;

    if (!thread)
	return 0;

    SDL_LockMutex (lock);
    result = playing;
    SDL_UnlockMutex (lock);
    return result;
}

void I_WinMidiSetVolume (int new_volume)
{
    int		channel;

    if (new_volume < 0)
	new_volume = 0;
    if (new_volume > 127)
	new_volume = 127;

    if (!thread)
    {
	volume = new_volume;
	return;
    }

    SDL_LockMutex (lock);
    volume = new_volume;
    for (channel = 0; channel < 16; channel++)
	SendChannelVolume (channel);
    SDL_UnlockMutex (lock);
}
