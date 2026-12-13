#ifndef __I_WINMIDI_H__
#define __I_WINMIDI_H__

int I_WinMidiInit (void);
void I_WinMidiShutdown (void);

int I_WinMidiLoad (const unsigned char* data, int length);
void I_WinMidiUnload (void);

void I_WinMidiPlay (int looping);
void I_WinMidiStop (void);
void I_WinMidiPause (void);
void I_WinMidiResume (void);
int I_WinMidiPlaying (void);

void I_WinMidiSetVolume (int volume);

#endif
