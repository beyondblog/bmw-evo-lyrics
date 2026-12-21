// SPDX-License-Identifier: MPL-2.0
/* Play, pause, next and previous for the phone's music, over MOST, to the
 * AuxiliaryInput player (FBlock 0x24) that publishes the song: the instance
 * whose AuxIn_TrackTime (0xC8E) ticks, 24.70 for CarPlay on NBT Evo.
 *
 * The song's state comes from that player too (observed()): playing while
 * its track time ticks (a changed C8E Status in the last kTickMs), paused
 * when it is there and does not; the song is a hash of its latest
 * TrackPosition (0x434) Status. Its position, name and length are unknown.
 *
 * The commands' parameters are not documented (HmiMain3D names the
 * functions: DeckStatusAuxIn 0x200, AuxIn_NextTrackPosition 0xC90,
 * AuxIn_PreviousTrackPosition 0xC91), so the controller
 *  - learns: a command another client (iDrive, the steering wheel) sends to
 *    the player, followed within 2.5 s by the song playing or changing (a
 *    pause: 2.5 s more, the time it takes to show), is that action's
 *    command, when it is one the package may send (its MOST tx rules);
 *  - else tries candidates in turn, and checks each press: the song must
 *    play or change within 3 s (pause: 5.5 s), else the next candidate
 *    goes next;
 *  - keeps what worked (save()/load(), a file in the data folder).
 * Pure: host-tested. */
#ifndef LYRICS_CONTROL_HPP
#define LYRICS_CONTROL_HPP

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

namespace control {

enum Kind { kPlay = 0, kPause = 1, kNext = 2, kPrev = 3, kKinds = 4 };
const char* kind_name(int kind);
/* "play", "pause", "next", "prev"; false for anything else. */
bool kind_from_name(const char* name, Kind* out);

enum Result { kIdle = 0, kSent, kWorked, kNoEffect, kNoPlayer, kNotSent, kBusy };
const char* result_name(int result);

const uint8_t kFBlock = 0x24;

struct Command {
  uint16_t fkt;
  uint8_t op;
  uint8_t len;
  uint8_t data[16];
};
/* "200 0 02" (function, op, the bytes); "C90 0 -" without bytes. */
void command_text(const Command& c, char* out, size_t size);
bool command_parse(const char* text, Command* out);

/* The song as the controller compares it. */
struct State {
  bool present, playing, paused;
  uint32_t song;       /* a hash of the player's TrackPosition (434) Status; 0 unknown */
  uint32_t elapsed_ms; /* 0: unknown (MOST's track time is not read as a position) */
};

/* Playing while the player's track time changed this recently. */
const uint64_t kTickMs = 2500;

class Controller {
 public:
  typedef bool (*SendFn)(void* context, uint8_t fblock, uint8_t inst, const Command& command);
  /* `debug`: a line for the debug log only (bytes seen on the bus). */
  typedef void (*NoteFn)(void* context, bool debug, const char* line);

  Controller();
  void init(SendFn send, NoteFn note, void* context);

  /* Every MOST message: the player's instance, others' commands to it. */
  void on_most(uint16_t src, uint16_t dst, uint8_t fblock, uint8_t inst, uint16_t fkt, uint8_t op,
               const uint8_t* data, size_t len, uint64_t now_ms);
  /* The song now, each step: what a command did; a press's time running out. */
  void song(const State& state, uint64_t now_ms);
  /* The player's song as MOST tells it (on_most): for song(). */
  State observed(uint64_t now_ms) const;
  /* Each step: a Get of the player's TrackPosition when the player is new
   * and twice a second while a next or previous waits for its effect (the
   * Status that answers tells of another song). */
  void ask(uint64_t now_ms);
  /* A button. */
  void press(Kind kind, uint64_t now_ms);

  /* The last press, for the screen. */
  uint32_t presses() const { return presses_; }
  Kind last_kind() const { return last_kind_; }
  Result last_result() const { return last_result_; }
  bool has_player() const { return player_inst_ >= 0; }
  int player_instance() const { return player_inst_; }

  /* What was learned or worked: "kind command" lines. */
  size_t save(char* out, size_t size) const;
  void load(const char* text);
  /* True once after learned commands changed (to save them). */
  bool take_changed();
  bool learned(Kind kind) const { return learned_[kind]; }

 private:
  enum { kSeen = 4, kHeard = 24 };
  /* Any client's command to any FBlock (but the cluster's drawing), for the
   * log when the song changes without our press: what iDrive really sends. */
  struct Heard {
    uint16_t src, dst;
    uint8_t fblock, inst;
    Command command;
    uint64_t at;
  };
  void tell_heard(const char* what, uint64_t window_ms, uint64_t now_ms);
  struct Seen {
    Command command;
    uint64_t at;
    bool used;
  };
  void note(const char* format, ...);
  void debug(const char* format, ...);
  void say(bool debug, const char* format, va_list args);
  void learn(Kind kind, const Command& command, const char* how, bool verified);
  const Command* candidate(Kind kind) const;
  void event(int what, uint64_t now_ms); /* 0 paused, 1 playing, 2 another song, 3 the song again */

  SendFn send_;
  NoteFn note_;
  void* context_;
  int player_inst_;
  uint16_t player_addr_;
  Seen seen_[kSeen];
  size_t seen_next_;
  Heard heard_[kHeard];
  size_t heard_next_;
  Command commands_[kKinds];
  bool learned_[kKinds], changed_;
  /* Learned by a press that worked: what iDrive is seen sending does not
   * replace it (on a car, its touches on CarPlay's screen did). */
  bool verified_[kKinds];
  /* What the last play or pause asked for: 1 playing, 0 paused, -1 none. */
  int expect_;
  uint64_t expect_at_;
  unsigned tried_[kKinds];
  /* The press waiting for its effect. */
  bool pending_;
  Kind pending_kind_;
  Command pending_command_;
  bool pending_guess_;
  uint64_t pending_at_, pressed_at_;
  uint32_t presses_;
  Kind last_kind_;
  Result last_result_;
  State last_;
  bool have_last_;
  /* The song as MOST tells it: the player's track time, the latest
   * TrackPosition Status of each instance. */
  enum { kTracks = 8 };
  struct Track {
    uint8_t inst;
    uint32_t hash;
  };
  Track tracks_[kTracks];
  size_t track_count_, track_next_;
  uint32_t tick_hash_;
  uint64_t ticked_at_;
  bool tick_seen_, asked_new_;
  uint64_t asked_at_;
};

}  // namespace control

#endif  // LYRICS_CONTROL_HPP
