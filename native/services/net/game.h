// SPDX-License-Identifier: MIT
// kiln.net: everything that touches game memory or calls game functions (docs/re/network.md). Every function here
// runs under a structured-exception guard and returns failure instead of crashing; none of them allocates.
#pragma once
#include <cstddef>
#include <cstdint>

#include "session_io.h"  // FrameSink, kMaxMessagesPerDrain, the read/free and alloc/commit/abort pairing

namespace knet {

// Layout constants from sigdb (net/*). -1 = unknown.
struct Layout {
    int64_t gs_sockets = -1;        // GameServer -> socket set
    int64_t sockets_machines = -1;  // socket set -> machine table
    int64_t machine_stride = -1;    // bytes per machine table entry
    int64_t machine_sockets = -1;   // entry -> Socket*[] (count at +8 after it)
    int64_t channel = -1;           // the game channel Kiln uses (12)
    int64_t gs_machines = -1;       // GameServer -> 17 machine slots {u32 peer; u8 flags}
    int64_t machine_count = -1;
    int64_t gs_records = -1;        // GameServer -> 16 player records
    int64_t rec_stride = -1, rec_count = -1, rec_state = -1, rec_peer = -1, rec_account = -1, rec_name = -1,
            rec_entity = -1;
    int64_t gc_sockets = -1;            // GameClient -> socket set
    int64_t client_server_sockets = -1; // client socket set -> Socket*[] toward the server machine
    int64_t entity_map = -1;            // ECS storage -> entity map (kiln.spawn's constants)
    int64_t entity_map_cap = -1, entity_records = -1, rec_parent = -1, rec_template = -1, rec_id = -1;
    int64_t player_state_map = -1;      // a player's replication object -> entity id to state map
    int64_t create_entity = -1, create_parent = -1;  // create reader's frame: rbp + these
    int64_t create_guid = -1;                         // the create's template GUID there (readers since 27054636)
    int64_t gs_session = -1;            // GameServer -> the session (net.disconnect; the socket set's first word too)
    // net.packet_pool (server-stall, dev.32.9): session -> provider wrapper -> online object -> its packet pool (inline), and
    // the pool's counters (docs/re/network.md "The receive livelock")
    int64_t session_provider = -1, provider_online = -1, online_pool = -1;
    int64_t pool_used = -1, pool_peak = -1, pool_allocs = -1, pool_capacity = -1, pool_stride = -1;
};

struct Ready {
    bool session_io = false;
    bool login_result = false;
    bool session_kick = false;
};

extern Layout L;
extern Ready R;

void set_owner(uint64_t owner);

struct MachineSlot {
    uint32_t peer;
    uint8_t flags;
};

struct Record {
    uint32_t slot;
    uint32_t connection;
    uint32_t peer;
    uint32_t state;
    uint32_t entity;
    uint64_t account;
    char name[64];
};

// Copies `n` bytes; false on a bad address.
bool read_mem(uintptr_t address, void* out, size_t n);

// Server half. `gs` = GameServer.
int read_machine_slots(uintptr_t gs, MachineSlot* out, int capacity);   // -1 on failure
int read_records(uintptr_t gs, Record* out, int capacity);              // -1 on failure
// The game socket of channel L.channel toward machine `peer` (0 when none), and the session that owns it.
uintptr_t server_socket(uintptr_t gs, uint32_t peer, uintptr_t* session);
// Client half. `gc` = GameClient. Socket of channel L.channel toward the server (0 when not connected).
uintptr_t client_socket(uintptr_t gc, uintptr_t* session, uintptr_t* socket_set);

// Reads every waiting message of `socket` into `sink` (session_io.h drain_messages: every read message is freed, also
// when the sink faults). Returns messages read, -1 when the game or the sink faulted.
int drain(uintptr_t session, uintptr_t socket, FrameSink sink, void* user);

// At the game's machine-loop read call (net/ClientMachineRead, net/ServerMachineRead), with SessionRead's arguments: for
// Kiln's channel, reads every waiting message of `socket` into `sink` and returns 0, the socket the game's read gets then
// (session_io.h take_at_game_read); for any other channel, or when Kiln cannot read here, returns `socket`.
// *taken = messages read (-1 when the game or the sink faulted).
uintptr_t take_at_read(uintptr_t session, uintptr_t socket, bool kiln_channel, FrameSink sink, void* user, int* taken);

// Sends one message (session_io.h send_message: an allocation is committed or aborted, also when the copy faults).
// Returns the game's allocation status (0 = sent), 0xFE = too big for the socket (capacity in *capacity), 0xFF = fault.
uint32_t send(uintptr_t session, uintptr_t socket, const uint8_t* data, uint32_t len, uint64_t* capacity);

// The game's login-failure message to machine `peer` (kick). False on fault.
bool login_failure(uintptr_t gs, uint32_t peer, uint8_t reason);

// The game's own kick of `machine` (SessionKickMachine, ban 0; docs/re/network.md "Ending a machine"), as an admin's kick
// calls it on the GameServer thread: it queues the session's kick command and returns; the session thread sends the
// machine its kick message and ends the connection about a second later. False on fault or without the function.
bool session_kick(uintptr_t gs, uint32_t machine);

// Calls the game's machine login with a login message of `type`, downstream of the subscribers at `below_priority` and
// above (they saw this login already): only lower-priority subscribers and the game run. False on fault.
bool machine_login(uintptr_t gs, uint32_t peer, uint8_t type, int32_t below_priority);

// The template GUID and parent id of an entity of the ECS storage `storage`. False: no such entity, or a fault.
bool entity_template(uintptr_t storage, uint32_t id, uint8_t guid[16], uint32_t* parent);

// The state of `id` in a player's replication object, 0 if it has none. *flags = the state's flag byte.
uintptr_t player_entity_state(uintptr_t player, uint32_t id, uint8_t* flags);

// The online layer's packet pool of the GameServer `gs` (net.packet_pool): four guarded pointer reads and the pool's
// counters, no lock (the counters are aligned words the game updates under its own lock: a reading may be a frame old,
// never a torn pointer). False on a fault or without the layout.
struct PacketPool {
    uint32_t used, peak, capacity, stride;
    uint64_t allocs;
};
bool read_packet_pool(uintptr_t gs, PacketPool* out);

}  // namespace knet
