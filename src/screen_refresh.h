#pragma once

// Screen refresh: Settings > Display > Refresh chooses how quickly typing shows on the screen, on every device whose
// panel has a tested fast waveform (FreeInk's quick refresh: the X4 Pro and the E1001). Clean (the default) is the
// fastest refresh that leaves no traces; Fast is quicker but can leave faint traces, so on Fast only typing frames use
// it: menus and the first note frame after one use Clean (beforeDraw, the panel's QuickRefresh::Clear). Neither adds a
// flashing full refresh. Ctrl+E swaps the two on any screen (the editor header says which for a moment). Ctrl+R (and
// "Refresh screen" in the editor menu) runs one full clean refresh. The choice is kept in NVS. On other devices every
// call does nothing and present() is false, so the Settings row and Ctrl+E stay hidden.
// Glass whose Fast waveform no device test has tuned (HalDisplay::quickRefreshTuned false: the X4 Classic, X4 Pros with
// other screens) offers Clean plus "Fast 1/2/3 (beta)" instead of Fast: 1 has the most frames (cleanest), 3 the
// fewest. Users keep the one they like; Ctrl+E steps through them all, as the Settings row does (Josh, 2026-12-14).
namespace refresh {

bool present();
bool beta();            // the Fast levels are beta (untuned glass)
void begin();           // at boot: restores the saved choice
void cycle(int dir);    // tuned: Clean <-> Fast; beta: Clean, Fast 1, 2, 3 in turn; saves the choice
const char* label();    // "Clean", "Fast" or "Fast 2 (beta)"

// Ctrl+E: the next choice, as cycle(1) (Clean <-> Fast; on beta glass Clean, Fast 1, 2, 3), then the editor header
// shows "Refresh: <label>" for 2.5 s.
void toggle();
const char* headerNote();   // that text while it shows, else nullptr
bool noteExpired();         // main loop: true once, when the note has just run out (the header is drawn again)

// The cursor style is kept per refresh mode: Clean starts as the thin bar, Fast as the cell block (Josh, 2026-12-18), and
// Settings > Editor > Cursor changes the one for the mode in use. applyCursor() sets editorCursorStyle from the mode
// (boot, after the settings load, and on every mode change); cursorChanged() keeps a changed style for that mode.
void applyCursor();
void cursorChanged();

// updateScreen, before every frame: writing = the note with nothing over it (editorWritingSurface). Picks the
// waveform the frame uses.
void beforeDraw(bool writing);

// The panel draws typing frames with a short waveform over the changed rows and keeps its power on between
// frames (FreeInk quick refresh). Where it is on, the editor also holds its header while keys arrive.
bool quick();

// Ctrl+R: one full clean refresh, run by loop() once the panel is idle.
void requestClean();

// The editor: a key press was applied; the next editor frame carries it.
void noteKey();
// The editor frame being drawn: true when the header should stay as it is (keys are arriving and the panel redraws
// only the changed rows, so a changed word count would stretch the window to the top of the screen). The caller
// draws the old header and loop() redraws it once typing pauses.
bool holdHeaderForTyping();
// The editor frame was sent to the panel (counts toward the automatic clean).
void frameSent();

// Main loop, every pass: busy = a refresh is running, a frame is waiting or one was just drawn. Powers the panel
// down after an idle pause, redraws a held header, runs a requested or automatic clean refresh.
void loop(bool busy);

}  // namespace refresh
