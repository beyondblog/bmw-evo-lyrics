// SPDX-License-Identifier: MPL-2.0
#include "most_port.hpp"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#include "nbt/app/log.hpp"
#include "nbt/most_wire.h"

namespace {

const uint16_t kTerminalKey = 0x8200, kSecondTerminalKey = 0x8202;

const char* result_name(unsigned code) {
  switch (code) {
    case NBT_MOST_SENT: return "sent";
    case NBT_MOST_NOT_ALLOWED: return "not allowed";
    case NBT_MOST_BAD_REQUEST: return "bad request";
    case NBT_MOST_NOT_UP: return "link not up";
    case NBT_MOST_NO_DESTINATION: return "no destination";
    case NBT_MOST_SEND_FAILED: return "send failed";
    case NBT_MOST_BUSY: return "busy";
  }
  return "?";
}

}  // namespace

MostPort::MostPort()
    : fd_(-1), request_(0), result_logs_(0), received_(0), dropped_(0), up_(false), query_next_(0) {
  memset(queries_, 0, sizeof(queries_));
}

bool MostPort::open() {
  const char* text = getenv("NBT_MOST_FD");
  if (!text || !*text) return false;
  char* end = NULL;
  const long fd = strtol(text, &end, 10);
  if (*end || fd < 3 || fd > 1023) return false;
  const int flags = fcntl(static_cast<int>(fd), F_GETFL);
  if (flags < 0) return false;
  (void)fcntl(static_cast<int>(fd), F_SETFL, flags | O_NONBLOCK);
  fd_ = static_cast<int>(fd);
  return true;
}

bool MostPort::send(const hud::Cmd& cmd) {
  if (fd_ < 0) return false;
  nbt_most_wire_message m;
  memset(&m, 0, sizeof(m));
  m.fblock = hud::kFBlock;
  m.inst = 0;
  m.fkt = cmd.fkt;
  m.op = hud::kOpStartResultAck;
  m.request = ++request_;
  m.data = cmd.data;
  m.length = cmd.len;
  uint8_t record[NBT_MOST_WIRE_HEADER + sizeof(cmd.data)];
  const long size = nbt_most_wire_encode_message(NBT_MOST_WIRE_SEND, &m, record, sizeof(record));
  if (size < 0) return false;
  return ::send(fd_, record, static_cast<size_t>(size), 0) == static_cast<ssize_t>(size);
}

bool MostPort::query(uint8_t fblock, uint8_t inst, uint16_t fkt, uint8_t op, const uint8_t* data, uint16_t len) {
  if (fd_ < 0) return false;
  nbt_most_wire_message m;
  memset(&m, 0, sizeof(m));
  m.fblock = fblock;
  m.inst = inst;
  m.fkt = fkt;
  m.op = op;
  m.request = ++request_;
  m.data = data;
  m.length = len;
  uint8_t record[NBT_MOST_WIRE_HEADER + 64];
  if (len > 64) return false;
  const long size = nbt_most_wire_encode_message(NBT_MOST_WIRE_SEND, &m, record, sizeof(record));
  if (size < 0) return false;
  queries_[query_next_] = m.request;
  query_next_ = (query_next_ + 1) % kQueries;
  const bool ok = ::send(fd_, record, static_cast<size_t>(size), 0) == static_cast<ssize_t>(size);
  nbt::app::log_debug("asked %02x.%02x.%03x op %x (request %u): %s", fblock, inst, fkt, op, m.request, ok ? "handed over" : "not sent");
  return ok;
}

void MostPort::pump(cluster::Engine* engine, Listener* listener, uint64_t now_ms) {
  if (fd_ < 0) return;
  static uint8_t record[NBT_MOST_WIRE_RECORD_MAX];
  static nbt_most_wire_entry entries[NBT_MOST_WIRE_REGISTRY_MAX];
  static uint16_t keys[NBT_MOST_WIRE_REGISTRY_MAX], addresses[NBT_MOST_WIRE_REGISTRY_MAX];
  for (int reads = 0; reads < 256; ++reads) {
    const ssize_t got = recv(fd_, record, sizeof(record), 0);
    if (got < 0) {
      if (errno == EINTR) continue;
      return; /* nothing waits (or the bridge is gone: the heartbeat will say) */
    }
    if (got == 0) return;
    const size_t length = static_cast<size_t>(got);
    switch (nbt_most_wire_type(record, length)) {
      case NBT_MOST_WIRE_STATE: {
        nbt_most_wire_state state;
        if (nbt_most_wire_decode_state(record, length, &state)) break;
        if (state.dropped != dropped_) {
          nbt::app::log_info("the bridge dropped %u messages it could not deliver so far", state.dropped);
          dropped_ = state.dropped;
        }
        nbt::app::log_info("MOST state: link %u, address %04x", state.link, state.address);
        up_ = state.link == NBT_MOST_LINK_UP;
        engine->on_link(up_, state.address, now_ms);
        break;
      }
      case NBT_MOST_WIRE_REGISTRY: {
        const long count = nbt_most_wire_decode_registry(record, length, entries, NBT_MOST_WIRE_REGISTRY_MAX);
        if (count < 0) break;
        uint16_t host = 0;
        bool second = false;
        size_t n = 0;
        for (long i = 0; i < count && i < static_cast<long>(NBT_MOST_WIRE_REGISTRY_MAX); ++i) {
          if (entries[i].key == kTerminalKey && !host) host = entries[i].address;
          if (entries[i].key == kSecondTerminalKey) second = true;
          keys[n] = entries[i].key;
          addresses[n] = entries[i].address;
          ++n;
        }
        if (second) nbt::app::log_info("the registry lists a second terminal 82/02");
        if (listener) listener->on_registry(keys, addresses, n, now_ms);
        engine->on_terminal(host, now_ms);
        break;
      }
      case NBT_MOST_WIRE_MESSAGE: {
        nbt_most_wire_message m;
        if (nbt_most_wire_decode_message(record, length, &m)) break;
        ++received_;
        if (m.dropped != dropped_) {
          nbt::app::log_info("the bridge dropped %u messages it could not deliver so far", m.dropped);
          dropped_ = m.dropped;
        }
        cluster::Message message;
        message.src = m.src;
        message.dst = m.dst;
        message.fblock = m.fblock;
        message.inst = m.inst;
        message.op = m.op;
        message.fkt = m.fkt;
        message.data = m.data;
        message.len = m.length;
        if (m.fblock == hud::kFBlock || (m.fblock == 0x52 && m.fkt == 0xCFF)) engine->on_message(message, now_ms);
        if (listener) listener->on_most(message, now_ms);
        break;
      }
      case NBT_MOST_WIRE_RESULT: {
        nbt_most_wire_result result;
        if (nbt_most_wire_decode_result(record, length, &result)) break;
        bool question = false;
        for (size_t i = 0; i < kQueries; ++i)
          if (queries_[i] && queries_[i] == result.request) question = true;
        if (question) {
          if (result.code != NBT_MOST_SENT) nbt::app::log_debug("a question was not sent: %s", result_name(result.code));
          break;
        }
        if (result.code != NBT_MOST_SENT) {
          if (result_logs_ < 20) {
            ++result_logs_;
            nbt::app::log_info("the bridge did not send a call to the cluster: %s (%u)", result_name(result.code), result.code);
          }
          engine->on_send_failed(now_ms);
        }
        break;
      }
      default:
        break;
    }
  }
}
