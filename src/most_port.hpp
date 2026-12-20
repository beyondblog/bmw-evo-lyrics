// SPDX-License-Identifier: MPL-2.0
/* The application's end of NBT Manager's MOST bridge (capability `most`,
 * the datagram socket NBT_MOST_FD; the manager's docs/most-bridge.md): calls
 * to the cluster's terminal go out as SEND records, and so do the questions
 * (Get) to the media FBlocks; the link's state, the registry and every
 * message the package may receive come in. The terminal's messages go to
 * the cluster engine, every other to a Listener (the text probe). */
#ifndef LYRICS_MOST_PORT_HPP
#define LYRICS_MOST_PORT_HPP

#include <stdint.h>

#include "cluster.hpp"

class MostPort : public cluster::Port {
 public:
  class Listener {
   public:
    virtual void on_most(const cluster::Message& message, uint64_t now_ms) = 0;
    /* The registry, as it came: fblock << 8 | instance, at a device. */
    virtual void on_registry(const uint16_t* keys, const uint16_t* addresses, size_t count, uint64_t now_ms) = 0;

   protected:
    ~Listener() {}
  };

  MostPort();
  /* From NBT_MOST_FD; false when the capability was not granted. */
  bool open();
  int fd() const { return fd_; }
  bool send(const hud::Cmd& cmd);
  /* A command to another FBlock (op 1: Get); false when it could not be
   * handed over. The bridge's answer is logged. */
  bool query(uint8_t fblock, uint8_t inst, uint16_t fkt, uint8_t op, const uint8_t* data, uint16_t len);

  /* Reads everything waiting and hands it on. */
  void pump(cluster::Engine* engine, Listener* listener, uint64_t now_ms);

  uint32_t received() const { return received_; }
  uint32_t dropped() const { return dropped_; }
  bool up() const { return up_; }

 private:
  enum { kQueries = 32 };
  int fd_;
  uint32_t request_;
  unsigned result_logs_;
  uint32_t received_, dropped_;
  bool up_;
  uint32_t queries_[kQueries]; /* request numbers of the questions, to tell their results */
  size_t query_next_;
};

#endif
