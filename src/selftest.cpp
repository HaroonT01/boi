#include "selftest.hpp"

#include "component/command.hpp"
#include "component/console.hpp"
#include "component/dedicated.hpp"
#include "component/demonware.hpp"
#include "component/dvar.hpp"
#include "component/friends.hpp"
#include "component/gsc.hpp"
#include "component/network.hpp"
#include "component/party.hpp"
#include "component/scheduler.hpp"
#include "component/server_list.hpp"
#include "component/steam.hpp"
#include "demonware/bit_buffer.hpp"
#include "demonware/byte_buffer.hpp"
#include "demonware/crypto.hpp"
#include "demonware/reply.hpp"
#include "game.hpp"
#include "log.hpp"
#include "utils/hook.hpp"

#include <windows.h>

#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace selftest {
namespace {
int failures = 0;
std::string received;

void check(const bool ok, const char *what) {
  logging::write("[test] %s  %s", ok ? "ok  " : "FAIL", what);
  failures += !ok;
}

void receive() {
  received = std::to_string(console::argument_count());
  for (int i = 0; i < console::argument_count(); ++i) {
    received += std::string{"|"} + console::argument(i);
  }
}

void prepare_thread() {
  static uint8_t buffers[4][0x4000];
  static void *values[5] = {buffers[0], buffers[1], buffers[2], buffers[3], nullptr};
  static union {
    engine::command_arguments arguments;
    uint8_t size[0x4000];
  } running;
  running.arguments.nesting = -1;
  values[4] = &running;

  const engine::parts &parts = engine::find();
  uint8_t **slots;
  asm("movl %%fs:0x2c, %0" : "=r"(slots));
  *reinterpret_cast<void ***>(slots[*parts.tls_index] + parts.thread_values_offset) = values;
  if (parts.main_thread_id) {
    *parts.main_thread_id = GetCurrentThreadId();
  }
}
} // namespace

void run_if_asked() {
  if (GetEnvironmentVariableW(L"BO1_CLIENT_SELFTEST", nullptr, 0) == 0) {
    return;
  }
  const engine::parts &parts = engine::find();
  check(parts.complete(), "all core engine parts found");
  if (parts.complete()) {
    prepare_thread();

    check(console::add("client_test", receive), "add a command");
    check(!console::add("client_test", receive), "a taken name is refused");

    console::run("client_test one two");
    check(received == "3|client_test|one|two", "run it from typed text, with its words");

    engine::setting *number = parts.register_int("client_number", 5, 1, 10, 0, "test number");
    check(number && number->current.integer == 5, "create a whole-number setting");
    check(console::find_setting("client_number") == number, "find it by name");

    console::run("client_number 7");
    check(number && number->current.integer == 7, "change it from typed text");
    check(!dvar::set_from_string("client_number", "99") && number && number->current.integer == 7,
          "a value outside its range is refused");

    engine::setting *decimal = parts.register_float("client_decimal", 65.0f, 65.0f, 120.0f, 0, "test decimal");
    check(decimal && decimal->current.decimal == 65.0f, "create a decimal setting");

    engine::setting *toggle = parts.register_bool("client_switch", false, 0, "test switch");
    console::run("client_switch 1");
    check(toggle && toggle->current.boolean, "create and change an on/off setting");

    console::add_client_commands();
    console::run("client_info");
    console::run("client_settings client_");
    console::run("client_commands client_");

    check(parts.com_frame_call != 0 && parts.com_frame != nullptr, "find WinMain Com_Frame call site");
    check(parts.sys_print != nullptr && parts.sys_print_conbuf_call != 0, "find Sys_Print and Conbuf_AppendText call");
    check(parts.cbuf_add_text != nullptr, "find Cbuf_AddText");

    check(hook::original_import("steam_api.dll", "SteamAPI_Init") != nullptr, "patch SteamAPI_Init IAT import");
    check(hook::original_import("steam_api.dll", "SteamAPI_RestartAppIfNecessary") != nullptr,
          "patch SteamAPI_RestartAppIfNecessary IAT import");
    check(hook::original_import("steam_api.dll", "SteamMasterServerUpdater") != nullptr,
          "patch SteamMasterServerUpdater IAT import");

    bool scheduled_ran = false;
    scheduler::once([&] { scheduled_ran = true; }, scheduler::pipeline::main);
    scheduler::execute(scheduler::pipeline::main);
    check(scheduled_ran, "scheduler executes queued main-thread task");

    std::string lambda_args;
    check(command::add("client_lambda", [&](const command::params &p) { lambda_args = p.join(1); }),
          "add a C++ lambda command");
    command::run_now("client_lambda hello black ops");
    check(lambda_args == "hello black ops", "C++ lambda command receives joined params");

    check(dvar::set_from_string("client_decimal", "95.5") && decimal && decimal->current.decimal == 95.5f,
          "dvar::set_from_string updates decimal setting");
    check(!dvar::set_from_string("client_decimal", "500.0") && decimal && decimal->current.decimal == 95.5f,
          "dvar::set_from_string refuses out-of-range decimal");
    if (decimal) {
      decimal->flags |= dvar::flag_cheat | dvar::flag_rom;
    }
    check(dvar::unlock("client_decimal") && decimal && (decimal->flags & (dvar::flag_cheat | dvar::flag_rom)) == 0,
          "dvar::unlock clears cheat/ROM flags");

    // Verify BO1 RawFile GSC scripting subsystem
    check(parts.gsc_complete(), "all BO1 GSC engine functions found");
    check(parts.rawfile_asset_calls.size() >= 10, "find all DB_FindXAssetHeader(RawFile) call sites");

    const std::string sample_gsc = "init()\n{\n    level thread onPlayerConnect();\n}\n";
    const auto packed = gsc::pack_rawfile_zlib(sample_gsc);
    std::string unpacked;
    check(gsc::unpack_rawfile_zlib(packed.data(), packed.size(), unpacked) && unpacked == sample_gsc,
          "gsc::pack_rawfile_zlib produces valid BO1 RawFile zlib stream");

    std::error_code ec;
    const std::filesystem::path tmp_scripts = std::filesystem::current_path(ec) / "_selftest_scripts";
    std::filesystem::remove_all(tmp_scripts, ec);
    std::filesystem::create_directories(tmp_scripts / "maps" / "mp", ec);

    {
      std::ofstream f1(tmp_scripts / "custom_mod.gsc", std::ios::binary);
      f1 << sample_gsc;
      std::ofstream f2(tmp_scripts / "maps" / "mp" / "_override.gsc", std::ios::binary);
      f2 << "main() { }\n";
      std::ofstream f3(tmp_scripts / "binary_bad.gsc", std::ios::binary);
      const char bin[6] = {'\x80', 'G', 'S', 'C', '\0', 'X'};
      f3.write(bin, sizeof(bin));
    }

    SetEnvironmentVariableW(L"BO1_CLIENT_SCRIPTS_DIR", tmp_scripts.c_str());
    gsc::clear_cache();

    const auto discovered = gsc::discover_scripts();
    check(discovered.size() == 3, "gsc::discover_scripts finds scripts recursively");
    bool saw_standalone = false, saw_override = false, saw_invalid = false;
    for (const auto &d : discovered) {
      if (d.asset_name == "custom_mod.gsc" && !d.is_override && d.valid_source) {
        saw_standalone = true;
      } else if (d.asset_name == "maps/mp/_override.gsc" && d.is_override && d.valid_source) {
        saw_override = true;
      } else if (d.asset_name == "binary_bad.gsc" && !d.valid_source) {
        saw_invalid = true;
      }
    }
    check(saw_standalone && saw_override && saw_invalid, "gsc classifies standalone, override, and binary scripts");

    engine::raw_file *loaded_custom = gsc::resolve_rawfile("custom_mod.gsc");
    std::string decoded_custom;
    check(loaded_custom && loaded_custom->len > 14 &&
              gsc::unpack_rawfile_zlib(reinterpret_cast<const uint8_t *>(loaded_custom->buffer),
                                       static_cast<size_t>(loaded_custom->len), decoded_custom) &&
              decoded_custom == sample_gsc,
          "gsc::resolve_rawfile packs valid plaintext GSC into BO1 RawFile");
    check(gsc::resolve_rawfile("maps/mp/_override.gsc") != nullptr, "gsc::resolve_rawfile loads stock script override");
    check(gsc::resolve_rawfile("binary_bad.gsc") == nullptr, "gsc::resolve_rawfile rejects binary file");
    check(gsc::resolve_rawfile("../custom_mod.gsc") == nullptr, "gsc::resolve_rawfile rejects path traversal");

    gsc::clear_cache();
    SetEnvironmentVariableW(L"BO1_CLIENT_SCRIPTS_DIR", nullptr);
    std::filesystem::remove_all(tmp_scripts, ec);

    // Verify Demonware crypto + split WSOCK32/WS2_32 IAT hooks + BO1 virtual endpoints
    {
      const auto hex = [](const uint8_t *buf, const size_t n) {
        static constexpr char digits[] = "0123456789abcdef";
        std::string s;
        s.reserve(n * 2);
        for (size_t i = 0; i < n; ++i) {
          s.push_back(digits[buf[i] >> 4]);
          s.push_back(digits[buf[i] & 0xF]);
        }
        return s;
      };
      const uint8_t abc[] = {'a', 'b', 'c'};
      const auto md5_abc = demonware::crypto::md5(abc, 3);
      const auto sha1_abc = demonware::crypto::sha1(abc, 3);
      const auto sha256_abc = demonware::crypto::sha256(abc, 3);
      check(hex(md5_abc.data(), md5_abc.size()) == "900150983cd24fb0d6963f7d28e17f72", "MD5 matches RFC 1321");
      check(hex(sha1_abc.data(), sha1_abc.size()) == "a9993e364706816aba3e25717850c26c9cd0d89d",
            "SHA-1 matches FIPS 180-4");
      check(hex(sha256_abc.data(), sha256_abc.size()) ==
                "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
            "SHA-256 matches FIPS 180-4");

      const char *hmac_key = "Jefe";
      const char *hmac_msg = "what do ya want for nothing?";
      const auto mac = demonware::crypto::hmac_sha1(reinterpret_cast<const uint8_t *>(hmac_key), 4,
                                                    reinterpret_cast<const uint8_t *>(hmac_msg), 28);
      check(hex(mac.data(), mac.size()) == "effcdf6ae5eb2fa2d27416d5f184df9c259a7c79", "HMAC-SHA1 matches RFC 2202");

      const auto key = demonware::auth_server::session_key();
      const auto iv = demonware::crypto::derive_iv(0x12345678U);
      const uint8_t plain[16] = {'B', 'O', '1', ' ', 'D', 'E', 'M', 'O', 'N', 'W', 'A', 'R', 'E', ' ', 'O', 'K'};
      const auto enc = demonware::crypto::des3_cbc_encrypt(key.data(), iv.data(), plain, sizeof(plain));
      const auto dec = demonware::crypto::des3_cbc_decrypt(key.data(), iv.data(), enc.data(), enc.size());
      check(enc.size() == 16 && std::memcmp(enc.data(), plain, 16) != 0 && dec.size() == 16 &&
                std::memcmp(dec.data(), plain, 16) == 0,
            "3DES-CBC encrypt/decrypt round-trip");
    }

    check(hook::original_import("wsock32.dll", "#52") != nullptr &&
              hook::original_import("wsock32.dll", "#18") != nullptr &&
              hook::original_import("ws2_32.dll", "#4") != nullptr &&
              hook::original_import("ws2_32.dll", "#10") != nullptr &&
              hook::original_import("ws2_32.dll", "#12") == nullptr &&
              hook::original_import("ws2_32.dll", "#19") != nullptr &&
              hook::original_import("ws2_32.dll", "#16") != nullptr,
          "patch split WSOCK32.dll and WS2_32.dll IAT imports for Demonware");

    check(demonware::resolve_virtual_ip("cod7-steam-auth.live.demonware.net") == demonware::auth_virtual_ip &&
              demonware::resolve_virtual_ip("cod7-pc-live.lsg.mmp3.demonware.net") == demonware::lobby_virtual_ip &&
              demonware::resolve_virtual_ip("cod7-stun.us.demonware.net") == demonware::stun_virtual_ip &&
              demonware::resolve_virtual_ip("example.com") == 0,
          "BO1 Demonware hostnames resolve to virtual loopback IPs");

    // End-to-end Auth, Lobby, Storage, Profiles, and STUN
    {
      demonware::auth().reset();
      demonware::bit_buffer req;
      req.set_use_data_types(false);
      req.write_bits(8, 28);
      req.set_use_data_types(true);
      req.write_uint32(1);
      req.write_uint32(steam::app_id());
      req.write_uint32(0xCAFEBABEU);
      const uint8_t ticket_blob[] = {'B', 'O', '1', 'T', 'I', 'C', 'K', 'E', 'T'};
      req.write_blob(ticket_blob, sizeof(ticket_blob));

      const auto framed_req = demonware::frame_unencrypted(req.bytes());
      demonware::auth().handle_input(framed_req.data(), framed_req.size());
      uint8_t out_buf[1024]{};
      const size_t n = demonware::auth().read_output(out_buf, sizeof(out_buf));
      uint32_t frame_len = 0;
      bool auth_ok = false;
      if (n > 5) {
        std::memcpy(&frame_len, out_buf, 4);
        if (frame_len + 4 == n && out_buf[4] == 0) {
          demonware::bit_buffer rep(out_buf + 5, n - 5, true);
          uint32_t rtype = 0, err = 99, seed = 0;
          std::vector<uint8_t> enc_client, srv_ticket;
          rep.set_use_data_types(false);
          rep.read_bits(8, rtype);
          rep.set_use_data_types(true);
          if (rtype == 29 && rep.read_uint32(err) && err == 0 && rep.read_uint32(seed) && seed == 0xCAFEBABEU &&
              rep.read_blob(enc_client) && enc_client.size() == 128 && rep.read_blob(srv_ticket) &&
              srv_ticket.size() == 128) {
            std::array<uint8_t, 24> tkey{};
            const auto h1 = demonware::crypto::sha1(ticket_blob, sizeof(ticket_blob));
            std::memcpy(tkey.data(), h1.data(), 20);
            std::memcpy(tkey.data() + 20, h1.data(), 4);
            const auto iv = demonware::crypto::derive_iv(seed);
            const auto dec = demonware::crypto::des3_cbc_decrypt(tkey.data(), iv.data(), enc_client.data(), 128);
            uint32_t magic = 0;
            std::memcpy(&magic, dec.data(), 4);
            const auto sk = demonware::auth_server::session_key();
            auth_ok = (magic == 0x0EFBADDEU) && (std::memcmp(dec.data() + 97, sk.data(), 24) == 0);
          }
        }
      }
      check(auth_ok, "Demonware auth server issues valid encrypted 128-byte ticket");
    }

    {
      const std::filesystem::path tmp_store = std::filesystem::current_path(ec) / "_selftest_dw_storage";
      std::filesystem::remove_all(tmp_store, ec);
      SetEnvironmentVariableW(L"BO1_CLIENT_STORAGE_DIR", tmp_store.c_str());

      demonware::lobby().reset();
      const auto hs_req = demonware::frame_unencrypted({0x02, 0x00, 0x00, 0x00});
      demonware::lobby().handle_input(hs_req.data(), hs_req.size());
      uint8_t buf[2048]{};
      const size_t hs_n = demonware::lobby().read_output(buf, sizeof(buf));
      check(hs_n >= 10 && buf[4] == 0 && buf[5] == 0x03 && demonware::lobby().handshake_complete(),
            "Demonware lobby LSG handshake succeeds");

      const auto sk = demonware::auth_server::session_key();
      auto call_rpc = [&](const uint8_t svc_id, const uint8_t task_id, const demonware::byte_buffer &args,
                          uint32_t &out_err, uint32_t &out_count, std::vector<uint8_t> &out_results) -> bool {
        std::vector<uint8_t> rpc_payload = {1, svc_id, task_id};
        rpc_payload.insert(rpc_payload.end(), args.bytes().begin(), args.bytes().end());
        const auto enc_frame = demonware::frame_encrypted(sk.data(), 42, rpc_payload);
        demonware::lobby().handle_input(enc_frame.data(), enc_frame.size());
        const size_t got = demonware::lobby().read_output(buf, sizeof(buf));
        if (got < 6 || buf[4] != 1) {
          return false;
        }
        uint32_t resp_iv = 0;
        std::vector<uint8_t> plain;
        if (!demonware::unframe_encrypted(sk.data(), buf + 5, got - 5, resp_iv, plain)) {
          return false;
        }
        demonware::byte_buffer r(plain, false);
        uint8_t rtype = 0;
        uint64_t tx = 0;
        uint32_t total = 0;
        if (!r.read_byte(rtype) || rtype != 1 || !r.read_uint64(tx) || !r.read_uint32(out_err)) {
          return false;
        }
        out_count = 0;
        out_results.clear();
        if (out_err == demonware::bd_no_error) {
          if (!r.read_uint32(out_count) || !r.read_uint32(total)) {
            return false;
          }
          out_results.assign(plain.begin() + 21, plain.end());
        }
        return true;
      };

      uint32_t rpc_err = 99, rpc_count = 0;
      std::vector<uint8_t> rpc_res;
      bool time_ok = false;
      if (call_rpc(12, 6, demonware::byte_buffer{}, rpc_err, rpc_count, rpc_res) && rpc_err == 0 && rpc_count == 1) {
        demonware::byte_buffer rb(rpc_res, true);
        uint32_t ts = 0;
        time_ok = rb.read_uint32(ts) && ts > 1700000000U;
      }
      check(time_ok, "bdTitleUtilities::getServerTime returns valid UTC timestamp");

      const std::vector<uint8_t> stats_blob = {0xDE, 0xAD, 0xC0, 0xDE, 0x01, 0x02, 0x03, 0x04};
      demonware::byte_buffer set_args;
      set_args.write_string("mpstats.bin");
      set_args.write_blob(stats_blob);
      const bool saved = call_rpc(10, 10, set_args, rpc_err, rpc_count, rpc_res) && rpc_err == 0;

      demonware::byte_buffer get_args;
      get_args.write_string("mpstats.bin");
      bool loaded_match = false;
      if (call_rpc(10, 12, get_args, rpc_err, rpc_count, rpc_res) && rpc_err == 0 && rpc_count == 1) {
        demonware::byte_buffer rb(rpc_res, true);
        std::vector<uint8_t> got_blob;
        loaded_match = rb.read_blob(got_blob) && got_blob == stats_blob;
      }
      check(saved && loaded_match, "bdStorage persists and reloads user stats/unlock files locally");

      const std::vector<uint8_t> prof_blob = {'P', 'R', 'O', 'F', 'I', 'L', 'E', '1'};
      demonware::byte_buffer pset_args;
      pset_args.write_blob(prof_blob);
      const bool psaved = call_rpc(8, 4, pset_args, rpc_err, rpc_count, rpc_res) && rpc_err == 0;
      bool ploaded = false;
      if (call_rpc(8, 3, demonware::byte_buffer{}, rpc_err, rpc_count, rpc_res) && rpc_err == 0 && rpc_count == 1) {
        demonware::byte_buffer rb(rpc_res, true);
        std::vector<uint8_t> got_prof;
        ploaded = rb.read_blob(got_prof) && got_prof == prof_blob;
      }
      check(psaved && ploaded, "bdProfiles persists and reloads local player profile");

      demonware::stun().reset();
      const uint8_t stun_req[4] = {0x1E, 0x02, 0x00, 0x00};
      demonware::stun().handle_datagram(0x0100007FU, 3074, stun_req, sizeof(stun_req));
      demonware::udp_datagram stun_rep;
      check(demonware::stun().pop_datagram(stun_rep) && !stun_rep.payload.empty() && stun_rep.payload[0] == 0x1F,
            "Demonware STUN server answers NAT/IP discovery");

      SetEnvironmentVariableW(L"BO1_CLIENT_STORAGE_DIR", nullptr);
      std::filesystem::remove_all(tmp_store, ec);
    }

    // Verify Networking (16-byte BO1 netadr_t, default port 3074)
    check(parts.network_complete(), "all BO1 network engine functions found");
    check(!parts.cl_oob_calls.empty() && !parts.svc_oob_calls.empty(),
          "find CL_ConnectionlessPacket and SVC_ConnectionlessPacket call sites");

    engine::netadr_t adr_default{}, adr_custom{}, adr_local{}, adr_bad{};
    check(network::parse_address("192.168.1.42", adr_default) &&
              network::format_address(adr_default) == "192.168.1.42:3074",
          "parse_address applies BO1 default port 3074");
    check(network::parse_address("10.0.0.5:28960", adr_custom) &&
              network::format_address(adr_custom) == "10.0.0.5:28960",
          "parse_address handles explicit IPv4:port");
    check(network::parse_address("localhost:3075", adr_local) &&
              adr_local.type == engine::netadr_type::loopback &&
              network::format_address(adr_local) == "localhost:3075",
          "parse_address handles localhost loopback");
    check(!network::parse_address("999.1.1.1", adr_bad) && !network::parse_address("127.0.0.1:70000", adr_bad) &&
              !network::parse_address("", adr_bad),
          "parse_address rejects invalid addresses and ports");

    const auto info =
        network::parse_info_string("\\hostname\\BO1 Dedicated\\mapname\\mp_nuked\\clients\\6\\sv_maxclients\\18");
    check(info.size() == 4 && info.at("hostname") == "BO1 Dedicated" && info.at("mapname") == "mp_nuked" &&
              info.at("clients") == "6",
          "parse_info_string parses CoD OOB infostrings");

    std::string oob_seen;
    network::on("clientPing", [&](const engine::netadr_t &from, const command::params &args) {
      oob_seen = network::format_address(from) + "|" + args.join(1);
      return true;
    });
    bool oob_consumed = false;
    command::add("clientPing", [&](const command::params &) {
      oob_consumed = network::dispatch_client_oob(0, adr_custom, nullptr);
    });
    command::run_now("clientPing hello server");
    check(oob_consumed && oob_seen == "10.0.0.5:28960|hello server",
          "network::on dispatches and consumes custom OOB packets");

    check(network::connect_to("127.0.0.1") && network::last_target() == "127.0.0.1:3074" &&
              !network::connect_to("127.0.0.1:99999"),
          "network::connect_to validates address and stores target");

    // Verify Dedicated Server component
    const bool ded_ok = game::identify().which == game::mode::singleplayer || parts.dedicated_complete();
    check(ded_ok, "dedicated server engine parts found (com_dedicated in MP)");
    const auto rot = dedicated::parse_rotation("gametype tdm map mp_nuked map mp_firingrange gametype dom map mp_summit");
    check(rot.size() == 3 && rot[0].gametype == "tdm" && rot[0].map == "mp_nuked" && rot[1].gametype == "tdm" &&
              rot[1].map == "mp_firingrange" && rot[2].gametype == "dom" && rot[2].map == "mp_summit",
          "dedicated::parse_rotation parses sv_mapRotation tokens");

    dedicated::set_rotation("gametype tdm map mp_nuked gametype dom map mp_summit");
    dedicated::rotation_entry r1, r2, r3;
    check(dedicated::next_rotation_entry(r1) && r1.map == "mp_nuked" && dedicated::next_rotation_entry(r2) &&
              r2.map == "mp_summit" && dedicated::next_rotation_entry(r3) && r3.map == "mp_nuked",
          "dedicated::next_rotation_entry advances and wraps around");

    const auto ded_info = network::parse_info_string(dedicated::build_info_string("chal123"));
    check(ded_info.count("hostname") && ded_info.at("mapname") == "mp_nuked" && ded_info.at("bo1client") == "1" &&
              ded_info.at("challenge") == "chal123",
          "dedicated::build_info_string formats valid infoResponse");

    check(dedicated::authorize_rcon("s3cr3t", "s3cr3t") && !dedicated::authorize_rcon("wrong", "s3cr3t") &&
              !dedicated::authorize_rcon("", ""),
          "dedicated::authorize_rcon enforces non-empty rcon password");

    check(dedicated::verify_client_connect(adr_custom, "\\name\\Player\\ownership_ticket\\test"),
          "dedicated::verify_client_connect invokes ownership ticket hook");

    // Verify Server List & Browser
    {
      const std::filesystem::path tmp_favs = std::filesystem::current_path(ec) / "_selftest_servers";
      std::filesystem::remove_all(tmp_favs, ec);
      SetEnvironmentVariableW(L"BO1_CLIENT_STORAGE_DIR", tmp_favs.c_str());
      server_list::clear();

      check(server_list::set_master("203.0.113.10") && server_list::master_address_string() == "203.0.113.10:20810",
            "server_list::set_master defaults to port 20810");

      engine::netadr_t srv1{}, srv2{};
      network::parse_address("198.51.100.10:3074", srv1);
      network::parse_address("198.51.100.20:3075", srv2);
      const auto wire = server_list::build_getservers_response({srv1, srv2});
      const auto parsed = server_list::parse_getservers_response(wire.data(), wire.size());
      check(parsed.size() == 2 && network::format_address(parsed[0]) == "198.51.100.10:3074" &&
                network::format_address(parsed[1]) == "198.51.100.20:3075",
            "server_list parses binary getserversResponse + EOT");

      server_list::handle_getservers_response(wire.data(), wire.size());
      server_list::handle_info_response(
          srv1, "\\hostname\\Nuketown 24/7\\mapname\\mp_nuked\\gametype\\tdm\\clients\\12\\sv_maxclients\\18");
      server_list::handle_info_response(srv2, dedicated::build_info_string("probe"));

      const auto all = server_list::snapshot();
      const auto filtered = server_list::snapshot("nuketown");
      check(all.size() == 2 && all[0].responded && filtered.size() >= 1 &&
                filtered[0].hostname == "Nuketown 24/7" && filtered[0].clients == 12,
            "server_list updates infoResponse entries and filters snapshot");

      check(server_list::add_favorite("198.51.100.30:3076") && server_list::load_favorites().size() == 1 &&
                server_list::remove_favorite("198.51.100.30:3076") && server_list::load_favorites().empty(),
            "server_list persists and removes favorite servers");

      check(server_list::join_index(1) && !network::last_target().empty(),
            "server_list::join_index connects to listed server");

      server_list::clear();
      SetEnvironmentVariableW(L"BO1_CLIENT_STORAGE_DIR", nullptr);
      std::filesystem::remove_all(tmp_favs, ec);
    }

    // Verify Friends & Parties (ready up, follow the leader, return to lobby)
    {
      const std::filesystem::path tmp_social = std::filesystem::current_path(ec) / "_selftest_social";
      std::filesystem::remove_all(tmp_social, ec);
      SetEnvironmentVariableW(L"BO1_CLIENT_STORAGE_DIR", tmp_social.c_str());
      friends::clear();
      party::reset();

      check(friends::add("Reznov", "198.51.100.40:3074", 0x0110000100002222ULL) && friends::count() == 1,
            "friends::add stores friend and assigns XUID");
      friends::clear();
      friends::reload();
      friends::friend_entry reznov{};
      check(friends::find("reznov", reznov) && reznov.xuid == 0x0110000100002222ULL &&
                reznov.address_str == "198.51.100.40:3074",
            "friends persists and reloads friends.txt across restarts");

      engine::netadr_t rez_adr{};
      network::parse_address("198.51.100.40:3074", rez_adr);
      friends::handle_presence_pong(
          rez_adr, "\\xuid\\110000100002222\\name\\Reznov\\state\\in_game\\server\\198.51.100.99:3074\\status\\tdm");
      friends::find("Reznov", reznov);
      check(reznov.state == friends::presence_state::in_game && reznov.current_server == "198.51.100.99:3074" &&
                friends::join("Reznov") && network::last_target() == "198.51.100.99:3074",
            "friends presence update and friends::join follow friend to server");

      struct steam_friends_stub {
        void *const *vtable;
      };
      auto *sf = static_cast<steam_friends_stub *>(steam::friends_interface_ptr());
      auto get_count = reinterpret_cast<int(__attribute__((thiscall)) *)(void *, int)>(sf->vtable[3]);
      auto get_by_idx = reinterpret_cast<uint64_t *(__attribute__((thiscall)) *)(void *, uint64_t *, int, int)>(
          sf->vtable[4]);
      auto get_rel = reinterpret_cast<int(__attribute__((thiscall)) *)(void *, uint64_t)>(sf->vtable[5]);
      auto get_state = reinterpret_cast<int(__attribute__((thiscall)) *)(void *, uint64_t)>(sf->vtable[6]);
      auto get_name = reinterpret_cast<const char *(__attribute__((thiscall)) *)(void *, uint64_t)>(sf->vtable[7]);
      uint64_t fetched_id = 0;
      get_by_idx(sf, &fetched_id, 0, 0x04);
      check(get_count(sf, 0x04) == 1 && fetched_id == 0x0110000100002222ULL && get_rel(sf, fetched_id) == 3 &&
                get_state(sf, fetched_id) == 1 && std::string(get_name(sf, fetched_id)) == "Reznov",
            "ISteamFriends vtable dynamically exposes local friends and presence");

      const uint64_t pid = party::create();
      check(pid != 0 && party::in_party() && party::is_leader() && !party::all_ready(),
            "party::create initializes lobby with local leader");

      check(party::handle_join(rez_adr, "\\xuid\\110000100002222\\name\\Reznov") &&
                party::snapshot().members.size() == 2 && !party::launch("198.51.100.55:3074", false),
            "party::handle_join adds member and launch waits until all members ready up");

      check(party::set_ready(true) && !party::all_ready() &&
                party::handle_ready(rez_adr, "\\xuid\\110000100002222\\ready\\1") && party::all_ready() &&
                party::launch("198.51.100.55:3074", false) &&
                party::snapshot().current_state == party::state::in_match &&
                network::last_target() == "198.51.100.55:3074",
            "party ready-up completes and party::launch transitions party to match");

      check(party::return_to_lobby("match ended") && party::snapshot().current_state == party::state::in_lobby &&
                party::snapshot().target_server.empty() && !party::all_ready(),
            "party::return_to_lobby returns party to lobby and resets ready flags");

      check(party::kick("Reznov") && party::snapshot().members.size() == 1 &&
                network::connect_to("198.51.100.66:3074") &&
                party::snapshot().current_state == party::state::in_match &&
                party::snapshot().target_server == "198.51.100.66:3074" && party::leave() && !party::in_party(),
            "party kick, leader auto-follow connect hook, and leave work cleanly");

      party::reset();
      engine::netadr_t leader_adr{};
      network::parse_address("198.51.100.70:3074", leader_adr);
      check(party::handle_invite(
                leader_adr, "\\party\\abc123\\leader\\Woods\\leader_xuid\\110000100003333\\mode\\mp") &&
                party::has_pending_invite() && party::accept_invite() && !party::has_pending_invite() &&
                party::in_party() && !party::is_leader(),
            "party invite reception and accept_invite join leader's party");

      const std::string synced_state =
          "\\party\\abc123\\state\\in_lobby\\leader\\110000100003333\\members\\"
          "110000100003333,Woods,198.51.100.70:3074,1;110000100001337,Local,127.0.0.1:3074,1";
      check(party::handle_state(leader_adr, synced_state) && party::snapshot().members.size() == 2 &&
                party::all_ready() &&
                party::handle_follow(leader_adr, "\\party\\abc123\\server\\198.51.100.88:3074") &&
                party::snapshot().current_state == party::state::in_match &&
                network::last_target() == "198.51.100.88:3074" &&
                party::handle_return(leader_adr, "\\party\\abc123\\reason\\intermission") &&
                party::snapshot().current_state == party::state::in_lobby && !party::all_ready(),
            "party follower syncs state, follows leader to server, and returns to lobby");

      check(friends::remove("Reznov") && friends::count() == 0, "friends::remove deletes friend from list and disk");

      party::reset();
      friends::clear();
      SetEnvironmentVariableW(L"BO1_CLIENT_STORAGE_DIR", nullptr);
      std::filesystem::remove_all(tmp_social, ec);
    }
  }
  logging::write("[test] %d failed", failures);
  TerminateProcess(GetCurrentProcess(), failures ? 1 : 43);
}
} // namespace selftest
