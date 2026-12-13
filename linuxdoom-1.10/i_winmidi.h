// Windows MIDI music player.
//
// Plays a standard MIDI file through the Windows MIDI output (winmm),
// normally the built-in "Microsoft GS Wavetable" synthesizer.
//
// It exists because SDL_mixer sets the music volume with
// midiOutSetVolume, which on modern Windows changes the volume of the
// whole program, sound effects included. This player never calls it:
// the music volume is applied to each channel's volume messages.
//
// One song is loaded at a time. All functions are called from the game
// thread; the player runs its own thread to send events on time.

#ifndef __I_WINMIDI_H__
#define __I_WINMIDI_H__

// Opens the MIDI output and starts the player thread.
// Returns 0 if there is no MIDI output; the other functions then do
// nothing.
int I_WinMidiInit (void);

// Stops the thread, frees the song and closes the MIDI output.
void I_WinMidiShutdown (void);

// Reads a MIDI file (MThd ...) into the player, replacing the current
// song. The data is copied, so the caller can free it.
// Returns 0 if the file can't be read.
int I_WinMidiLoad (const unsigned char* data, int length);

// Stops and frees the current song.
void I_WinMidiUnload (void);

// Starts the loaded song from the beginning. A looping song starts
// again when it ends; otherwise it stops.
void I_WinMidiPlay (int looping);

// Stops the song and silences its notes.
void I_WinMidiStop (void);

// Pause silences the notes and holds the song's place;
// resume continues from there.
void I_WinMidiPause (void);
void I_WinMidiResume (void);

// Returns 1 while a song is playing or paused.
int I_WinMidiPlaying (void);

// Music volume from 0 (silent) to 127 (as the song wrote it).
// Takes effect immediately.
void I_WinMidiSetVolume (int volume);

#endif
