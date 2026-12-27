#include "bd_core_services.hpp"

#include "bd_profiles.hpp"
#include "bd_storage.hpp"

#include <atomic>
#include <cstring>
#include <ctime>
#include <memory>
#include <mutex>
#include <unordered_map>

namespace demonware {
namespace {
void send_empty_ok(service_server *server) {
  service_reply reply(1, server->next_transaction_id(), bd_no_error);
  server->send_reply(reply);
}

// Service 4: bdStats
class bd_stats final : public service {
public:
  bd_stats() : service(4, "bdStats") {
    for (uint8_t task : {uint8_t{1}, uint8_t{2}, uint8_t{3}, uint8_t{4}, uint8_t{5}, uint8_t{6}, uint8_t{7}}) {
      register_task(task, [](service_server *s, byte_buffer *) { send_empty_ok(s); });
    }
  }
};

// Service 6: bdMessaging
class bd_messaging final : public service {
public:
  bd_messaging() : service(6, "bdMessaging") {
    for (uint8_t task : {uint8_t{1}, uint8_t{2}, uint8_t{3}, uint8_t{4}}) {
      register_task(task, [](service_server *s, byte_buffer *) { send_empty_ok(s); });
    }
  }
};

// Service 7: bdBandwidthTest
class bd_bandwidth_test final : public service {
public:
  bd_bandwidth_test() : service(7, "bdBandwidthTest") {
    register_task(1, [](service_server *s, byte_buffer *) { send_empty_ok(s); });
  }
};

// Service 12: bdTitleUtilities
class bd_title_utilities final : public service {
public:
  bd_title_utilities() : service(12, "bdTitleUtilities") {
    register_task(6, [](service_server *s, byte_buffer *) {
      service_reply reply(1, s->next_transaction_id(), bd_no_error);
      byte_buffer res;
      res.write_uint32(static_cast<uint32_t>(std::time(nullptr)));
      reply.add_result(res);
      s->send_reply(reply);
    });
  }
};

// Service 21: bdMatchMaking (local session management for private/custom lobbies)
class bd_matchmaking final : public service {
public:
  bd_matchmaking() : service(21, "bdMatchMaking") {
    register_task(1, [this](service_server *s, byte_buffer *b) { create_session(s, b); });
    register_task(2, [this](service_server *s, byte_buffer *b) { update_session(s, b); });
    register_task(3, [this](service_server *s, byte_buffer *b) { delete_session(s, b); });
    register_task(4, [this](service_server *s, byte_buffer *b) { find_sessions(s, b); });
    register_task(5, [this](service_server *s, byte_buffer *b) { find_sessions(s, b); });
  }

private:
  void create_session(service_server *server, byte_buffer *buffer) {
    const uint64_t sid = next_session_id_.fetch_add(1, std::memory_order_relaxed);
    std::vector<uint8_t> meta = buffer->bytes();
    {
      std::lock_guard lock(mutex_);
      sessions_[sid] = std::move(meta);
    }
    service_reply reply(1, server->next_transaction_id(), bd_no_error);
    byte_buffer res;
    res.write_blob(&sid, sizeof(sid));
    reply.add_result(res);
    server->send_reply(reply);
  }

  void update_session(service_server *server, byte_buffer * /*buffer*/) { send_empty_ok(server); }

  void delete_session(service_server *server, byte_buffer *buffer) {
    std::vector<uint8_t> sid_blob;
    if (buffer->read_blob(sid_blob) && sid_blob.size() == sizeof(uint64_t)) {
      uint64_t sid = 0;
      std::memcpy(&sid, sid_blob.data(), sizeof(sid));
      std::lock_guard lock(mutex_);
      sessions_.erase(sid);
    }
    send_empty_ok(server);
  }

  void find_sessions(service_server *server, byte_buffer * /*buffer*/) { send_empty_ok(server); }

  std::mutex mutex_;
  std::atomic<uint64_t> next_session_id_{0x0001000000000001ULL};
  std::unordered_map<uint64_t, std::vector<uint8_t>> sessions_;
};

// Service 23: bdCounter
class bd_counter final : public service {
public:
  bd_counter() : service(23, "bdCounter") {
    register_task(1, [](service_server *s, byte_buffer *) { send_empty_ok(s); });
    register_task(2, [](service_server *s, byte_buffer *) { send_empty_ok(s); });
  }
};

// Service 27: bdDML (geolocation / country metadata)
class bd_dml final : public service {
public:
  bd_dml() : service(27, "bdDML") {
    auto respond_geo = [](service_server *s, byte_buffer *) {
      service_reply reply(1, s->next_transaction_id(), bd_no_error);
      byte_buffer res;
      res.write_string("US");
      res.write_string("US");
      res.write_string("CA");
      res.write_string("Los Angeles");
      res.write_float(34.0522f);
      res.write_float(-118.2437f);
      reply.add_result(res);
      s->send_reply(reply);
    };
    register_task(2, respond_geo);
    register_task(3, respond_geo);
  }
};

// Service 28: bdGroups
class bd_groups final : public service {
public:
  bd_groups() : service(28, "bdGroups") {
    register_task(1, [](service_server *s, byte_buffer *) { send_empty_ok(s); });
    register_task(2, [](service_server *s, byte_buffer *) { send_empty_ok(s); });
  }
};
} // namespace

void register_default_services(lobby_server &lobby) {
  lobby.register_service(std::make_unique<bd_stats>());
  lobby.register_service(std::make_unique<bd_messaging>());
  lobby.register_service(std::make_unique<bd_bandwidth_test>());
  lobby.register_service(std::make_unique<bd_profiles>());
  lobby.register_service(std::make_unique<bd_storage>());
  lobby.register_service(std::make_unique<bd_title_utilities>());
  lobby.register_service(std::make_unique<bd_matchmaking>());
  lobby.register_service(std::make_unique<bd_counter>());
  lobby.register_service(std::make_unique<bd_dml>());
  lobby.register_service(std::make_unique<bd_groups>());
}
} // namespace demonware
