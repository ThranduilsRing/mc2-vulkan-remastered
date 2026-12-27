# Multiplayer: how a two-player match works

Two players play one mission together against the computer. Each PC runs the whole simulation; the wire carries only the players'
orders, one checksum per step and the end of the match. A lobby match changes no campaign (`resultRoute` in `code/net/match_end.h`).
This page is a map of the code in `code/net/` and `code/coop_page.cpp` for developers; the player's view is in `docs/release-notes/0.2.0.md`.

## The pieces
| File | What it does |
|---|---|
| `code/coop_page.cpp` | the Multiplayer page: tabs, buttons, the waiting room, the sentences for errors |
| `code/net/internet_match.cpp` | `InternetMatch`: the path of an internet match as one state machine, no socket of its own |
| `code/net/lobby_client.cpp` | `LobbyClient`: the client of the list of open games, on its own thread |
| `code/net/nat.cpp` | `StunProbe` (the public address), `Meeting` (two PCs behind routers find each other), `PortMapper` (the router's port, through libplum) |
| `code/net/session.cpp` | `Session`: the ENet link, the hello, the mission file transfer, the timing probes, the load barrier |
| `code/net/lockstep.cpp` | `Lockstep`: the orders and checksums of each step |
| `code/net/runtime.cpp` | the glue: the lobby, the match settings, the trace file, the orders from the game, the end |
| `code/net/match_end.h`, `match_ui.h`, `script_view.h`, `sim_rules.h` | small rule tables: where the result goes, the Leave question, the script camera, the rules number |

## How a match starts: the menu (`code/coop_page.cpp`)
- The main menu only sets the flag behind `lobbyVisible()` (`code/net/runtime.h`). `mc2::coop_page::draw` draws the page every frame,
  calls `mc2::net::pumpLobby`, and calls `mc2::net::closeLobby` when the page goes away. `mc2::coop_page::shutdown` does the same at the end of the program.
- Two tabs: INTERNET and HOME NETWORK. The internet tab exists only when a service address is set. `serviceAddress()` reads the gate
  `MC2_MP_SERVICE`; a set but empty value hides the internet part, otherwise `lobbyServiceUrl` (`code/net/lobby_client.h`) is used.
- HOME NETWORK (`drawHomePart`): one Address field; a bare number is a port to host on. HOST GAME calls `mc2::net::openLobby(true, allInterfacesEndpoint(typed), mission)`.
  JOIN GAME calls `openLobby(false, endpoint, {})` with the typed PC name or address. FIND GAME calls it with the IPv4 broadcast address and the port.
- The mission picker (`Picker::begin`, `Picker::draw`): the 24 stock missions `mc2_01`..`mc2_24`, or the missions of an installed campaign, read on a worker
  thread by `PlayerFrontEnd::scanPackMissions`. Hosting a campaign mission mounts it first through the `Mount` callback that `mc2::coop_page::draw` gets from the menu.
- INTERNET (`drawConsent`, then `drawInternetPart`): nothing contacts the list service or a STUN server before CONTINUE. CONTINUE makes the service
  (`makeLobbyService` in `code/net/internet_match.cpp`) and the `InternetMatch`. The page shows OPEN GAMES with JOIN, a CODE field with JOIN BY CODE, and
  HOST A GAME with ONLY WITH CODE or SHOW IN THE OPEN LIST and HOST GAME. Closing the page calls `internetClose`, which calls `InternetMatch::cancel`.
- `internetSetup` fills the `Setup`: the protocol number, `build` (16 hex digits of `internetBuildText()`), `mods` (`internetModsText()`, a hash of the
  active mod and its add-ons), the player's name, the mission and its title. JOIN BY CODE cleans the code with `lobbyNormalizeCode`; a wrong one gets the sentence of `internetErrorText("bad_code")`.

## How a match starts: the list service (`code/net/lobby_client.cpp`)
- `LobbyClient` starts its thread with the first request (`push` calls `ensureThread`); the game takes the answers once per frame with `poll()`. Nothing is sent before a request.
- `execute` sends one request at a time: the list (`GET /games?proto=N`), a host (`POST /games`), a guest (`POST /join`), the host's long wait
  (`POST /games/<id>/wait`) and `POST /games/<id>/close`. With a native IPv6 port it uses the `/v2` routes and falls back to `/v1` when the service has no v2 (`send`).
- What a host sends: `v`, `proto`, `build`, `name` (at most 24 characters), `mission` (64), `title` (48), `mods`, `private`, the public `port`, `local`
  (`homeList`: only private IPv4 home addresses, four at most) and `udp` (only the public IPv4 address, `addUdp`). A guest sends the same without name, mission
  and title, plus its `code` or `id`. The wait sends the `token` and the guests already delivered (`seen`); close sends the `token`.
- Everything the service says is untrusted. `parseGames`, `parseHosted`, `parseGuests` and `parseJoined` check every field (`isHex16`, `validId`, `validCode`,
  `privateAddress`, `validV4`, `validV6`); `parseObject` refuses a nesting deeper than 16; `Http::write` drops an answer over `lobbyMaxAnswerBytes`.
- Failed requests wait longer each time (`emit` with `backOff` 1: 2 seconds, doubling up to 60). The proxy comes from the environment or, on Windows, from the user's
  manual proxy setting (`systemProxy`); it is never logged. `failedStep` logs the step a request failed at, never an address.

## How a match starts: an internet match (`code/net/internet_match.cpp`)
`InternetMatch::step` walks the phases Idle, Opening, Finding, Registering, Waiting, Joining, Meeting, Connected, Failed:
1. Opening: `mc2::net::openMeetingLobby` (`code/net/runtime.cpp`) binds the socket to every interface and connects to nobody. Once it is open (`InternetNat::ready`) the page calls `natStart`.
2. Finding: `StunProbe` (`code/net/nat.cpp`) asks two STUN servers from the game's own socket, and `PortMapper` asks the router (UPnP, NAT-PMP or PCP through libplum).
   `chosenPort` takes the port a STUN server saw, or the router's own port when the router picks a port per destination (`symmetric`). It waits at most `publicPortWaitMs` (3 s).
   No port at all: the match fails with a sentence that still offers typed addresses and the home network button.
3. Host: `service_.host` registers the game (Registering); the Hosted event brings the code (Waiting, "Waiting for the other player ..."). The list refreshes every
   `listEveryMs` (10 s). Every `portRefreshMs` (25 s) the host asks for its port again and registers anew when its address or port moved (`Relist`).
4. Guest: `service_.join` (Joining); the Joined event brings the host's addresses and `startMeeting` begins the meeting. A host starts a meeting for every guest the
   Guests event brings, one at a time (`queue_`).
5. Meeting (`Meeting` in `code/net/nat.cpp`): both sides send a 17-byte packet (the magic `MC2M`, a kind, the 8-byte number of the match, the sender's mark) every 100 ms
   to at most 8 addresses and for at most 10 s; the first address that answers with the right number wins (`reached`). Only the given addresses are written to; a packet
   with the right number from another address is counted (`strangers_`) and dropped. The number is the guest's 16-hex-digit id (`meetingNumber`). `Session::Impl::natPump`
   (`code/net/session.cpp`) sends these datagrams through the ENet socket and then connects ENet to the address that answered.
6. Connected: the host closes its list entry (`closeHosted`). Is the other player still missing after 10 s, the host fails with "Press HOST GAME to try again". A failed
   meeting sends the host back to Waiting with a notice (`notice()`); the guest fails with the reason and the hint to try the home network button (`homeHint`).

## How a match starts: the handshake (`code/net/session.cpp`)
- The link is ENet (reliable UDP): one peer, two channels, packets of at most `maxPacketBytes` (256 KB), a worker thread (`Session::Impl::start`; `service` runs every 5 ms).
  The default port is 23460 (`directAddress`, `allInterfacesEndpoint`). Every packet carries one byte before its payload (`Wire`, sent by `transmit`): Hello, Sync, Timing, Loaded, Application.
- On connect the host compares the connect data with its protocol number. A different one is disconnected at once with the host's own number
  (`refusalText(versionsDiffer(...))`). `protocolVersion` is 15 (`session.h`); numbers below `firstVersionCode` (8) are close codes.
- The hello (`hello`, `fields`) is the `Identity`: the digest of the simulation code, the digest of the content, the mission name, the capabilities, the roster size,
  the seed, the `syncData` flag, the match settings, the destruction-effects digest and the named content components. There is no player name in it.
- `parseHello` refuses a packet over 48 KB, a wrong magic or version, an empty mission, an invalid camera or match settings on either side, and another seed. `negotiate`
  requires a common rules number that is exactly `simulationRules`, support for two players, the same `syncData`, the transfer capabilities and the same roster
  (up to `maxRosterTarget`, 16). Last, the code digest must be equal.
- `matchHello` refuses another mission, a campaign mission whose `components` differ (the "campaign-layers" hash of the mounted add-ons, built by `prepareLobbyMission` in
  `code/net/runtime.cpp`), different `destructionEffects`, and, when no files travel, a different `content` ("content SHA-256 mismatch", with the differing components for the log).
- Lobby order: a guest opens with the mission name `lobby`; the host's `service` answers with its hello and both wait (`awaitingLayers`, `pendingHost`). The guest reads the
  host's offered mission (`pendingMission`), mounts it and reads its files (`pumpLobby`), then `resumeLobby` sends the second hello with the real mission. The hello is checked again there.
- A refused visitor is disconnected with the host's protocol number (`enet_peer_disconnect_later`) and `dropVisitor` keeps the host's lobby open for the next one. `lastRefusal`
  gives the sentence, which the page shows as a notice (`lobby.notice`). `refusalText` uses fixed words only: a host never shows text that a visitor sent.
- Mission files (`SimTransfer`): the host lists its files in batches of 128 (`next`: name, size, SHA-256, `hashOnly`); the guest answers which ones it needs (`receive`, phase
  Entry); the host streams them in 60 KB chunks (`chunk`) on the bulk channel; the guest writes them into a private folder `mp-<process id>-...` (`createCacheDirectory`, which
  also removes the folders of dead processes) and checks the SHA-256 of every file (phase Chunk); the last packet carries the digest of the whole manifest (`simFinish`),
  which becomes `contentHash`. Limits: `maxSimFiles` (24,576 files) and `maxSimDataBytes` (about 72 MB).
- What counts as simulation data: `simDataPath` and `simDataRow` (missions, objects, terrain, the defs under rules, units, chassis, weapons, armor and equipment,
  `data/tgl`, `data/anim_overrides`), listed by `simEntries` (`code/net/runtime.cpp`). `Session::Impl::mountLocked` hands the files to the game with `vfs::setMatchData`,
  together with a verifier that hashes a downloaded file again on every open.
- Timing (`LinkSetup`): both sides first settle their frame rate (Settling: 30 frames less than 50 ms apart, or 6 s), then the host sends four probes (Measuring) and takes the
  smallest round trip time and the smallest variation between two probes; `delayForRtt` turns them into the input delay, 3 to 12 steps (Ready).
- Load barrier: `takeLobbyStart` calls `missionLoading(true)`; the first `prepareTick` of the mission calls `missionLoading(false)` (LOADED); `service` sends the Loaded
  marker; `connected()` is true only when both sides sent and received it for the same load (`Impl::loaded`).

## How a match starts: the waiting room
- `LobbyState` (`session.h`, `session.cpp`): the host offers its mission (`offer`), both say ready (`ready`), and the host starts (`start`) only when `canStart()` holds:
  offered, both ready, not started, no error. The guest checks the offered name with `lobbyMissionValid` (a stock `mc2_01`..`mc2_24` or `<campaign>::mission:<stem>`);
  anything else sets the error "MP invalid lobby message or premature start". `drawWaitingRoom` (`code/coop_page.cpp`) shows it.
- A visitor that never says hello is dropped after `Timeouts::join` (10 s); one that stops answering during the file transfer after `visitorIdle` (30 s); the lobby as a
  whole after 600 s (`pumpLobby`, "MP loading timeout (600 seconds)"). `lobbyErrorText` (`code/coop_page.cpp`) turns the common errors into sentences.

## What must be equal on both PCs
- The protocol number (`protocolVersion`) and the simulation code digest (`simCodeHash`): the admitted compiler (`simulationTarget` in `code/net/sim_rules.h`), the values
  of the simulation gates and three import flags. Otherwise: "different simulation settings or incompatible builds".
- `MC2_DETERMINISTIC_RNG` on and an admitted compiler on both (`openLobby` and `beginMission` in `code/net/runtime.cpp` refuse otherwise).
- The mission, the seed, the rules number (`simulationRules`), the roster size, the `syncData` flag, the destruction-effects digest and, for a campaign mission, the add-ons
  (`components`). Without a file transfer, the whole content digest.
- The same mission files in the end: after the transfer both mount the same bytes; `verifyCache` and the mount verifier stop the match when a downloaded file changes.
- Not the match settings: `applyMatchSettings` (`code/net/runtime.cpp`) makes the host's difficulty, unlimited ammo, CPU Phong retire, real line of sight, mouse profile,
  camera view and camera lens the law for both (`mc2::options::matchSettings`). The guest only needs valid values of its own (`validMatchSettings`, `Identity::validCamera`).
  `prepareTick` checks again at the second hello ("MP match rules changed during loading").
- In the internet list, `gameState` (`code/net/internet_match.cpp`) compares `build`, then `mods`, and says "available", "different setup" or "other mods". It is a hint; the hello decides.

## What is never sent to the other player
- Game state. In a match `Lockstep::receive` knows three kinds of packet only: a batch of orders (with the film-skip flag), a state checksum and the match end.
  No positions, no camera, no selection, no chat, no pause, no save. There is no packet to resume a match.
- The bytes of models, clips and private files. `checksumOnly` (`code/net/runtime.cpp`) puts `data/tgl`, `data/anim_overrides`, private imports (`vfs::privateImport`,
  an imported campaign made from the player's own copy) and every mission `.pak` but the selected map into `LocalAssets`; `readSimFile` hashes them in chunks and puts
  only the SHA-256 into the manifest (`hashOnly`). The other PC must have the same bytes already, or the transfer stops with a sentence (`SimTransfer::receive`:
  "different model or animation mods", "The campaign files differ"). A host refuses to stream a checksum in place of a file; a guest never writes a digest into its cache.
- The player's name, the list token and the proxy: they go to the list service (`LobbyClient::execute`) or stay on the PC. The `Identity` has no name field and no match packet carries one.
- Other players' addresses are used for the meeting only: `startMeeting` writes only to the addresses the service handed on, and leaves out the ones that are this PC's own.
- The solo campaign's files. The lobby plays in a private user folder `mp-sessions/<stamp>` (`prepareLobbyDirectory`) with copies of the preference files, so a match never
  writes into the player's own preferences, saves or campaign script slots (`matchCampaignVars` in `runtime.h`).

## How a match stays in step
- `prepareTick` (`code/net/runtime.cpp`) makes the `Lockstep` once both sides are loaded: slot 0 is the host, slot 1 the guest (`localSlot`), with the delay from `Session::inputDelay`.
- An order: the game calls `mc2::net::submitLocal`, which refuses a unit of the other player (`owns`; `moverOwner` in `lockstep.h`: the host commands the first half of the
  starting units, the guest the second half; up to three units: unit 0 and the rest). `Lockstep::queue` stamps it with its step (`completed + delay + 1`), the source
  `peerSourceBase + slot`, a sequence number and commander 0, and keeps at most 128 orders in one batch.
- `prepareTick` then calls `Lockstep::seal` (the orders for one step leave as one packet) and `flushOutgoing` (`Session::send`). `Lockstep::receive` checks that each batch is for
  the next expected step, with the right source, sequence numbers and issuer; any other packet is a fault that stops the match.
- `Lockstep::ready` is true when both batches for the next step are here, the other game's checksums are at most `hashWindow` (30) steps behind, and nobody ended. `Mission::update`
  (`code/mission_update.cpp`) asks `prepareTick()` before every step; a false answer defers the step (`s_tickClock.defer`), the camera and the interface keep running at frame
  rate, and after half a second `Mission::render` (`code/mission.cpp`) draws "Waiting for other player" (`waitingForPeer`). The tick clock runs at 1.0 in a match.
- `Lockstep::beginTick` gives both batches, slot 0 first; `admitAgreedOrder` puts each order into the mission's order queue. A refused order is traced (`R` row) and does not block the peer's next orders.
- After each step the game reports its state checksum to `stateHashes`, which writes the `H` row and calls `Lockstep::finishTick`. `Lockstep::compare` sets `MP_DESYNC tick=N`
  on a difference; `checkError` writes `[MP_DESYNC]` with both checksums to the trace and stops the match with `closeDesync`.
- The intro film: Esc calls `requestMovieSkip`, the flag travels with the next sealed batch, and both skip at the same agreed step (`skipAgreed`, `movieSkipAgreed`,
  `applyAgreedMovieSkip` in `code/ablmc2_camera.cpp`). The options page stays closed (`optionsDecision` in `match_ui.h`); saves and autosaves are off (`Mission::updateTickClock` in `code/mission_update.cpp`).
- Script cameras and callouts tick with the steps (`scriptCamera` and `scriptCallout` in `script_view.h`, ticked in `Mission::updatePass`), so the frame rate never decides what a
  script sees. A script's result 9999 ends a match as a draw on both sides (`Mission::updatePass`).
- Timeouts: `progressTimeout` (`session.h`) stops a match after 120 s without an agreed step and a start after 600 s; `Timeouts` lets ENet drop a silent peer between
  `minimum` (15 s) and `maximum` (30 s) (`connectTo`); a load that makes no progress for a minute stops with `loadStalled` (`Session::Impl::service`).
- The end: `missionEnded` writes the `T` row and `Lockstep::finishMission` sends the outcome after the last checksum. `pumpMissionEnd` holds the result back until both games
  finished the last step with the same outcome (`endAgreed`), the link is gone, or 5 s passed (`endWaitDone` in `match_end.h`); another step or outcome stops both. The result page is `ResultPage`; `tallyMatch` counts it.

## What happens on disconnect
- Leaving on purpose: Esc opens the Leave question (`LeaveQuestion` in `match_ui.h`, drawn by `syncLeaveDialog` in `code/mechcmd2_frame.cpp`); the match runs on behind it.
  Leave calls `leaveMatch` (`code/net/runtime.cpp`): close code `closeLeft`, a `LEAVE` trace row, `endMission`, then `SessionStopped`, which `DoGameLogic` catches and answers with `returnToMenuAfterStop`.
  No sentence is shown to a player who left (`stopSentence`).
- The other player is gone: ENet reports the disconnect; `Session::Impl::service` stores the close code and sets the error "MP peer disconnected". `prepareTick` lets the step this game
  already holds run first (its `H` row and, if it is the last one, its end come after it) and stops only when the next step is not held (`Lockstep::stop`). `fail` then names the cause
  (`stopReason`): `closeLost` is a lost connection, `closeLeft` is the other player leaving, `closeDesync` is the games no longer matching. `stopSentence` is shown at the main menu with the path of the trace.
- Close codes (`Session`): 0 lost, 1 fault, 2 left, 3 desync, 4 load stall; 8 and up are protocol numbers.
- In the lobby: a visitor who leaves before the link is ready is forgotten (`dropVisitor`) and the host waits on; a guest sees the sentence of `lobbyErrorText`. A host is told "A player tried to join, but their game ended the connection."
- Afterwards nothing of the match stays: `endMission` resets the session, the lockstep, the roster and the mounted match data (`clearMatchData`); `destroyAfterResult` (`match_end.h`)
  tears a lobby match down after its result; `takeStopNotice` hands the notice out once. A `--host` or `--join` run ends the program with exit code 3 (`exitStatus`).

## Command line and proof rows
- `configure` (`code/net/runtime.cpp`) reads `--host [endpoint]`, `--join endpoint`, `--mp-roster N` (top the starting units up to N, `coopTopUp` in `lockstep.h`) and `--mp-user-dir <folder>` (private preferences and logs, `redirectLogs`).
- `readOrders` reads `orders.txt` from that folder for every match: `protocol N`, `delay <ms>`, `skip`, `move x y`, `stop`, `attack <part>`, `hunt <part>`, `gmove`, `ownmove dx dy`, `reject`, `rejectother`, `desync`, `end win|loss|draw`.
- The trace (`session.trace`, then `session-2.trace` ...): rows `CONTENT`, `SIMULATION`, `IDENTITY`, `LISTENING`, `SIM_DATA`, `CAPABILITIES`, `SETTINGS`, `LOADED`, `NETWORK`, `C` (order), `R` (refused), `H` (checksums), `UNIT`, `SELECTED`, `OBJ`, `T`, `END`, `STOP`, `LEAVE`, `REFUSED`.
