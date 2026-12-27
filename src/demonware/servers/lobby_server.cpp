#include "lobby_server.hpp"

#include "../../log.hpp"
#include "../byte_buffer.hpp"
#include "../reply.hpp"
#include "auth_server.hpp"

namespace demonware {
lobby_server::lobby_server(const uint32_t virtual_ip) : tcp_server("ops2-pc-lobby.prod.demonware.net", virtual_ip) {}

void lobby_server::register_service(std::unique_ptr<service> svc) {
  if (!svc) {
    return;
  }
  const uint8_t id = svc->id();
  services_[id] = std::move(svc);
}

uint64_t lobby_server::next_transaction_id() { return transaction_id_.fetch_add(1, std::memory_order_relaxed); }

void lobby_server::send_reply(const service_reply &reply) {
  const auto key = auth_server::session_key();
  const uint32_t counter = iv_counter_.fetch_add(1, std::memory_order_relaxed);
  queue_output(frame_encrypted(key.data(), counter, reply.serialize()));
}

void lobby_server::handle_frame(const uint8_t *data, const size_t len) {
  if (!data || len < 2) {
    return;
  }
  const uint8_t is_encrypted = data[0];
  if (is_encrypted == 0) {
    handle_unencrypted(data + 1, len - 1);
    return;
  }

  const auto key = auth_server::session_key();
  uint32_t client_iv = 0;
  std::vector<uint8_t> decrypted;
  if (!unframe_encrypted(key.data(), data + 1, len - 1, client_iv, decrypted)) {
    logging::write("[dw/lobby] failed to decrypt/verify encrypted frame (%zu bytes)", len);
    return;
  }
  handle_rpc(decrypted.data(), decrypted.size());
}

void lobby_server::handle_unencrypted(const uint8_t *payload, const size_t len) {
  if (len == 0) {
    return;
  }
  const uint8_t opcode = payload[0];
  // Demonware LSG unencrypted handshake:
  //   0x02 (client hello / server ticket) -> reply 0x03 (server hello / ready, error 0)
  //   0x01 (keepalive / init)             -> reply 0x01 (ack)
  byte_buffer reply;
  reply.set_use_data_types(false);
  if (opcode == 0x02) {
    reply.write_byte(0x03);
    reply.write_uint32(bd_no_error);
    reply.write_uint32(iv_counter_.load(std::memory_order_acquire));
    handshake_complete_.store(true, std::memory_order_release);
    logging::write("[dw/lobby] LSG handshake complete");
  } else {
    reply.write_byte(opcode);
    reply.write_uint32(bd_no_error);
  }
  queue_output(frame_unencrypted(reply.bytes()));
}

void lobby_server::handle_rpc(const uint8_t *payload, const size_t len) {
  if (len < 3) {
    return;
  }
  // Standard Demonware LSG RPC header:
  //   [uint8 type == 1][uint8 service_id][uint8 task_id][typed bdByteBuffer args...]
  const uint8_t msg_type = payload[0];
  if (msg_type != 1) {
    // Heartbeat / control message (e.g., type 0 or 7): acknowledge cleanly.
    byte_buffer ack;
    ack.set_use_data_types(false);
    ack.write_byte(msg_type);
    ack.write_uint32(bd_no_error);
    const auto key = auth_server::session_key();
    const uint32_t counter = iv_counter_.fetch_add(1, std::memory_order_relaxed);
    queue_output(frame_encrypted(key.data(), counter, ack.bytes()));
    return;
  }

  const uint8_t service_id = payload[1];
  const uint8_t task_id = payload[2];
  byte_buffer args(payload + 3, len - 3, true);
  tasks_handled_.fetch_add(1, std::memory_order_relaxed);

  const auto it = services_.find(service_id);
  if (it != services_.end()) {
    if (it->second->exec_task(this, task_id, &args)) {
      return;
    }
    logging::write("[dw/lobby] unhandled task %u on service %u (%.*s); returning empty OK", task_id, service_id,
                   static_cast<int>(it->second->name().size()), it->second->name().data());
  } else {
    logging::write("[dw/lobby] unhandled service %u task %u; returning empty OK", service_id, task_id);
  }

  // Graceful fallback (like BOIII): keep the client moving on non-critical telemetry/social services.
  service_reply fallback(1, next_transaction_id(), bd_no_error);
  send_reply(fallback);
}
} // namespace demonware
