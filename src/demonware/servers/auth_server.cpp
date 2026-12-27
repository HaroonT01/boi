#include "auth_server.hpp"

#include "../../component/steam.hpp"
#include "../../log.hpp"
#include "../bit_buffer.hpp"
#include "../crypto.hpp"
#include "../reply.hpp"

#include <cstring>
#include <ctime>
#include <vector>

namespace demonware {
namespace {
// Deterministic 24-byte session key shared between our local auth_server and lobby_server.
constexpr std::array<uint8_t, 24> k_session_key = {
    0x42, 0x4F, 0x32, 0x43, 0x4C, 0x49, 0x45, 0x4E, 0x54, 0x5F, 0x44, 0x57,
    0x5F, 0x53, 0x45, 0x53, 0x53, 0x49, 0x4F, 0x4E, 0x5F, 0x4B, 0x45, 0x59,
};

#pragma pack(push, 1)
struct auth_ticket {
  uint32_t magic;        // 0x0EFBADDE
  int8_t type;           // 0
  uint32_t title_id;     // BO2 title ID
  uint32_t time_issued;  // UTC seconds
  uint32_t time_expires; // UTC seconds + 24h
  uint64_t license_id;
  uint64_t user_id;
  char username[64];
  uint8_t session_key[24];
  uint8_t padding[7];
};
#pragma pack(pop)
static_assert(offsetof(auth_ticket, session_key) == 97);
static_assert(sizeof(auth_ticket) == 128);
} // namespace

auth_server::auth_server(const uint32_t virtual_ip) : tcp_server("ops2-pc-auth.prod.demonware.net", virtual_ip) {}

std::array<uint8_t, 24> auth_server::session_key() { return k_session_key; }

void auth_server::handle_frame(const uint8_t *data, const size_t len) {
  if (!data || len < 2) {
    return;
  }
  // Byte 0 is encrypted flag (0 for auth), followed by bdBitBuffer payload.
  bit_buffer in(data + 1, len - 1, true);
  uint32_t packet_type = 0;
  in.set_use_data_types(false);
  if (!in.read_bits(8, packet_type)) {
    return;
  }
  in.set_use_data_types(true);

  uint32_t version = 0;
  uint32_t title_id = 0;
  uint32_t iv_seed = 0;
  std::vector<uint8_t> steam_ticket;

  in.read_uint32(version);
  in.read_uint32(title_id);
  in.read_uint32(iv_seed);
  in.read_blob(steam_ticket);

  // Derive 24-byte 3DES ticket-wrapping key from the client's auth ticket (or fallback to session key).
  std::array<uint8_t, 24> ticket_key = k_session_key;
  if (!steam_ticket.empty()) {
    const auto h1 = crypto::sha1(steam_ticket.data(), steam_ticket.size());
    std::memcpy(ticket_key.data(), h1.data(), 20);
    std::memcpy(ticket_key.data() + 20, h1.data(), 4);
  }

  // Reply opcode convention in Demonware BDAuth: request opcode + 1 (28 -> 29, 7 -> 8, 12 -> 13).
  const uint8_t reply_type = static_cast<uint8_t>(packet_type + 1);
  logging::write("[dw/auth] request type=%u title=%u iv_seed=%#x ticket_bytes=%zu -> reply=%u", packet_type, title_id,
                 iv_seed, steam_ticket.size(), reply_type);
  send_auth_reply(reply_type, iv_seed, title_id, ticket_key.data());
  auth_count_.fetch_add(1, std::memory_order_relaxed);
}

void auth_server::send_auth_reply(const uint8_t reply_type, const uint32_t iv_seed, const uint32_t title_id,
                                  const uint8_t ticket_key[24]) {
  auth_ticket client_ticket{};
  client_ticket.magic = 0x0EFBADDEU;
  client_ticket.type = 0;
  client_ticket.title_id = title_id;
  client_ticket.time_issued = static_cast<uint32_t>(std::time(nullptr));
  client_ticket.time_expires = client_ticket.time_issued + 86400U;
  client_ticket.license_id = 0;
  client_ticket.user_id = steam::user_id();
  std::strncpy(client_ticket.username, steam::player_name(), sizeof(client_ticket.username) - 1);
  std::memcpy(client_ticket.session_key, k_session_key.data(), k_session_key.size());

  const auto iv = crypto::derive_iv(iv_seed);
  const std::vector<uint8_t> encrypted_client = crypto::des3_cbc_encrypt(
      ticket_key, iv.data(), reinterpret_cast<const uint8_t *>(&client_ticket), sizeof(client_ticket));

  // Server ticket is opaque to the client and echoed back to lobby_server during LSG handshake.
  std::vector<uint8_t> server_ticket(128, 0);
  std::memcpy(server_ticket.data(), k_session_key.data(), k_session_key.size());

  bit_buffer out;
  out.set_use_data_types(false);
  out.write_bits(8, reply_type);
  out.set_use_data_types(true);
  out.write_uint32(bd_no_error);
  out.write_uint32(iv_seed);
  out.write_blob(encrypted_client.data(), encrypted_client.size());
  out.write_blob(server_ticket.data(), server_ticket.size());

  queue_output(frame_unencrypted(out.bytes()));
}
} // namespace demonware
