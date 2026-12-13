// Windows MIDI music player. See i_winmidi.h for the interface.
//
// How it works:
//
// 1. Loading. A MIDI file holds one or more tracks, each a list of
//    events separated by delays counted in "ticks". ParseMidi reads
//    every track, puts all events in one list sorted by tick, then
//    turns ticks into microseconds using the file's tempo events.
//    The result is a flat list of (time, message) pairs.
//
// 2. Playing. PlayerThread wakes about once a millisecond, advances
//    the song clock by the real time that has passed, and sends every
//    event whose time has come with midiOutShortMsg.
//
// 3. Volume. A MIDI song sets each channel's loudness with controller
//    7 ("channel volume"). The player remembers the value the song
//    asked for and sends it scaled by the music volume. When the music
//    volume changes, it resends all 16 channels at once, so the change
//    is heard immediately and the song keeps playing.
//
// The song state below is shared by the game thread and the player
// thread, so every access to it, and every MIDI message sent, happens
// with the lock held.
//
// This file includes windows.h, which defines its own "boolean" type,
// so it must not include DOOM's doomtype.h.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <windows.h>
#include <mmsystem.h>

#include "i_sdl.h"
#include "i_winmidi.h"


// An event ready to play: when, in microseconds from the start of the
// song, and the MIDI message packed as winmm wants it (status byte in
// the low byte, then the first and second data bytes).
typedef struct
{
    Uint64	time;
    Uint32	msg;
} midievent_t;

// An event while the file is being read, before times are known.
// order keeps events with the same tick in file order through the
// sort. A tempo event has tempo set and value holding microseconds per
// quarter note; any other event has a packed MIDI message in value.
typedef struct
{
    Uint32	tick;
    Uint32	order;
    Uint32	value;
    int		tempo;
} rawevent_t;

// Growable list of raw events. failed is set if memory runs out.
typedef struct
{
    rawevent_t*	list;
    int		count;
    int		cap;
    int		failed;
} rawlist_t;


static HMIDIOUT		midi_out;
static SDL_mutex*	lock;
static SDL_Thread*	thread;		// NULL until I_WinMidiInit succeeds
static int		quit;		// tells the player thread to exit

// The loaded song
static midievent_t*	events;
static int		numevents;
static Uint64		song_length;	// microseconds, up to the last track's end

// Playback position
static int		next_event;	// index of the next event to send
static Uint64		song_counter;	// performance-counter ticks played so far
static int		playing;	// started and not yet stopped or ended
static int		paused;
static int		looping;

static int		volume = 127;		// music volume, 0 to 127
static int		channel_volume[16];	// volume each channel's song asked for


// Big-endian 32-bit value, as used in MIDI file headers
static Uint32 ReadBE32 (const unsigned char* p)
{
    return ((Uint32) p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3];
}

// Reads a MIDI variable-length number (7 bits per byte, top bit set on
// all but the last byte) and advances *pos past it.
// Returns 0 if it runs past end or is longer than 4 bytes.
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

// Appends an event to the list, doubling its size when full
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

// qsort comparison: by tick, then by the order the events were read
static int CompareRaw (const void* a, const void* b)
{
    const rawevent_t*	x = a;
    const rawevent_t*	y = b;

    if (x->tick != y->tick)
	return x->tick < y->tick ? -1 : 1;
    return x->order < y->order ? -1 : x->order > y->order;
}

// Reads the events of one track (the bytes from p to end) into raw.
// Channel messages are kept; tempo events are kept if use_tempo is
// set; SysEx and other meta events are skipped. Stops at the track's
// end event or at the first malformed event, keeping what came before.
// Returns the tick the track ended at.
static Uint32 ReadTrack (const unsigned char* data, int p, int end,
			 int use_tempo, rawlist_t* raw)
{
    Uint32	tick = 0;
    int		running = 0;	// last channel status byte, for running status

    while (p < end && !raw->failed)
    {
	Uint32	delta;
	Uint32	len;
	int	status;

	if (!ReadVarLen (data, &p, end, &delta) || p >= end)
	    break;
	tick += delta;

	// "Running status": an event may leave out its status byte and
	// reuse the previous channel message's.
	if (data[p] & 0x80)
	    status = data[p++];
	else if (running)
	    status = running;
	else
	    break;

	if (status == 0xff)
	{
	    // Meta event: type, length, data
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
		break;		// end of track
	}
	else if (status == 0xf0 || status == 0xf7)
	{
	    // SysEx: length, data
	    if (!ReadVarLen (data, &p, end, &len) || len > (Uint32) (end - p))
		break;
	    p += len;
	}
	else if (status > 0xf0)
	{
	    // Not valid in a MIDI file
	    break;
	}
	else
	{
	    // Channel message: program change (0xCn) and channel pressure
	    // (0xDn) have one data byte, the others two.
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

// Reads a whole MIDI file into a list of timed events.
// On success, sets *out (to be freed by the caller), *outcount and
// *outlength (microseconds) and returns 1.
static int ParseMidi (const unsigned char* data, int length,
		      midievent_t** out, int* outcount, Uint64* outlength)
{
    rawlist_t	raw = { NULL, 0, 0, 0 };
    midievent_t* ev;
    int		tracks;
    int		division;	// ticks per quarter note, or per second if SMPTE
    int		smpte = 0;
    int		pos;
    int		t;
    int		i;
    int		n;
    Uint32	endtick = 0;
    Uint32	tempo;		// microseconds per division unit
    Uint32	base_tick = 0;
    Uint64	base_time = 0;

    // Header chunk: "MThd", length (at least 6), format, track count,
    // division
    if (length < 14 || memcmp (data, "MThd", 4) != 0
	|| ReadBE32 (data + 4) < 6 || ReadBE32 (data + 4) > (Uint32) length - 8)
	return 0;
    tracks = (data[10] << 8) | data[11];
    division = (data[12] << 8) | data[13];
    if (division & 0x8000)
    {
	// SMPTE timing: frames per second (stored negative) times ticks
	// per frame gives ticks per second, and tempo events don't apply.
	smpte = 1;
	division = -(signed char) data[12] * data[13];
    }
    if (division <= 0)
	return 0;
    tempo = smpte ? 1000000 : 500000;	// 500000 = 120 beats per minute

    // Track chunks. Chunks with other names are skipped; a chunk
    // running past the end of the data is cut short.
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

    // All tracks play at once, so merge them into one time line
    qsort (raw.list, raw.count, sizeof(*raw.list), CompareRaw);

    ev = malloc ((raw.count + 1) * sizeof(*ev));
    if (!ev)
    {
	free (raw.list);
	return 0;
    }

    // Convert ticks to microseconds. Each time is measured from the
    // last tempo change, so rounding errors don't build up.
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


// Sends a controller change on a channel
static void SendController (int channel, int controller, int value)
{
    midiOutShortMsg (midi_out, 0xb0 | channel | (controller << 8)
		     | (value << 16));
}

// Sends the channel's volume, scaled by the music volume
static void SendChannelVolume (int channel)
{
    SendController (channel, 0x07, channel_volume[channel] * volume / 127);
}

// Sends one song event. Channel volume changes are remembered and sent
// scaled; everything else goes out as it is.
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

// Silences all channels: sustain pedal off (64), then all sound off
// (120), which also cuts notes in their release
static void SoundsOff (void)
{
    int		channel;

    for (channel = 0; channel < 16; channel++)
    {
	SendController (channel, 0x40, 0);
	SendController (channel, 0x78, 0);
    }
}

// Puts every channel in a clean state for a new song: all sound off
// (120), reset all controllers (121), and the standard default channel
// volume of 100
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

// The player thread. Holds the lock except while sleeping, so the game
// thread can only change the song between passes.
static int PlayerThread (void* unused)
{
    Uint64	last = SDL_GetPerformanceCounter ();
    Uint64	freq = SDL_GetPerformanceFrequency ();

    (void) unused;
    SDL_LockMutex (lock);
    while (!quit)
    {
	Uint64	now = SDL_GetPerformanceCounter ();

	// The clock only runs while playing, so a pause holds the
	// song's place. Counting raw counter ticks and converting the
	// total avoids losing a fraction of a microsecond each pass.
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
    // MIDI_MAPPER is Windows' default MIDI output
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

    // Parse without the lock, so the player thread isn't held up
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

    // Notes sounding now are cut and don't come back on resume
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

    // Before init, just remember it; ResetChannels applies it later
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
