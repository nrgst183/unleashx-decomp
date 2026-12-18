# Xbox Live

(Not in the original.) The `XboxLive` menu action (application mode 11)
opens the Xbox Live screen. It does what the MS dashboard's Xbox Live area
and its Live Today panel do:

* sign an account in to Xbox Live, inside the dash;
* show who's online, game invites, friend requests and the message of the
  day;
* answer requests and invites, remove friends, and ask someone to be a
  friend;
* open the MS online dashboard for everything else.

**Not usable with a retail service yet.** RXDK's Xbox Live library, which
this uses, turned out to be Microsoft's March 2002 pre-release version
(compared in xemu against the MS online dashboard's retail 5849 library):

* **Sign-in:** its machine-account request names the KDC `macs.xbox.com`
  with a fixed serial `999999999999` and older pre-authentication data;
  retail uses `MACS.XBOX.COM`, the console's serial, and pre-authentication
  types 204, 206 (with the client version), 2 and 131. A retail service
  such as Insignia won't accept it.
* **Storage:** it keeps the machine account and the hard disk's accounts
  in its own layout (config sectors 1-3, records signed with the key
  "Mar/2002 SDK"). Retail keeps an index in sector 3 and one account per
  sector from 4. So signing in here on a real Xbox would replace the
  console's retail machine account. Don't, until the new client is in.
  (The account lists, here and in the game saves screen, already use the
  retail store: [The account store](#the-account-store).)
* **Network:** its XNet reads only the old V1 network fields, so manual DNS
  servers with an automatic address aren't used (see
  [Settings](SETTINGS.md#the-xboxs-network-settings)).
* **Secure connection:** its key exchange with the security gateway and
  its encrypted packets (ESP) are an older protocol than retail's (XSP),
  so even with the right tickets it couldn't talk to a retail gateway.
* **Service requests:** its HTTP header is `User-Agent: 5/1.0` with no
  `Content-type`; retail sends `User-Agent: 5/1.00.5849` and
  `Content-type: xon/5`.

So the dash gets its own Xbox Live client, in `src/live` (`Xl*`), written
from what the retail library does and checked against the MS online
dashboard in xemu. It needs only ordinary sockets from the network
library (RXDK's plain XNet), and does its own cryptography, so it's
tested on a PC too. Done so far: the account store, Kerberos and the
security gateway's key exchange and secure packets (below). Still to come:
the small TCP inside the secure packets, putting the steps together into
a sign-in, and the services (presence and friends, the account pages).

The default menu has the screen under System, after the Game Saves Manager.
The code is `CXboxLive` in `src/app/XboxLive.cpp` (the screen) and
`CLiveSession` in `src/system/LiveSession.cpp` (signing in and the friends
list).

## The screen

At the top is the status:

* **Not signed in:** "Choose an account to sign in to Xbox Live", or why
  signing in failed.
* **While signing in:** "Signing in ...".
* **Signed in:** "<gamertag> is signed in to Xbox Live", then the friends
  online, game invites and friend requests. Under those, "You have a message
  from Xbox Live" when the service says so, else the first line of the
  message of the day.

Below the status is the list:

* **Friends** and **Sign Out**, while an account is signed in.
* The Xbox Live accounts: the hard disk's (up to 8), then the account on
  each memory unit that's in. Each shows the MS dashboard's account picture,
  its gamertag, and where it is ("Signed in, ..." or ", passcode").
* **Network Settings**: the dash's own Network page, which is the MS
  dashboard's network settings and connection test
  ([SETTINGS.md](SETTINGS.md#the-xboxs-network-settings)).
* **New Account**, **Recover Account** and **Online Dashboard**: pages of
  the online dashboard (below).

A on an account opens its menu:

* **Sign In** (unless it's the one signed in);
* **Friends**: the friends view when it's signed in, else the online
  dashboard's;
* **Voice Chat**, **Messages**, **Account Management** (the online
  dashboard's);
* **Appear Offline** / **Appear Online** (when it's the one signed in):
  friends see it offline, while it stays signed in. That's the presence
  state only (`XOnlineNotificationSetState`), as the MS online dashboard's
  voice chat option.
* **Sign Out** (when it's the one signed in).

B closes the menu, then the screen. Signing in carries on while you use the
rest of the dash.

### Passcode

An account with a passcode asks for it before signing in. A box takes four
presses of the d-pad, X, Y and the triggers, shown as stars; B cancels. The
presses are checked against the account's stored passcode (the Xbox keeps
them as 1-6, 9 and 10 for up, down, left, right, X, Y and the triggers). A
wrong one says "That's not the account's passcode." and nothing is sent.

### Friends

The friends view lists the signed-in account's friends:

* **Each friend:** a dot (lit when online), the gamertag, and a status line:
  * "Online";
  * "Playing <game>": the game's name from Xbox Live, else from its
    `E:\UDATA\<id>\TitleMeta.xbx`, else its title id;
  * ", invited you to play";
  * "Wants to be your friend";
  * "Friend request sent";
  * "Offline".
* **A on a friend:**
  * for a friend request: Accept, Decline or Block;
  * for a game invite: Accept Game Invite or Decline;
  * for a friend in a game that can be joined: Join Game
    (`XOnlineFriendsJoinGame`);
  * Remove Friend.

  After accepting an invite or joining, the game starts (Control Panel,
  System, Xbox Live: **Launch Games From Invites**, `<LiveLaunchGames>` in
  Config.xml, on by default; off, it only says which game to start):
  * **Which game:** the disc's, if its `default.xbe` is the friend's title,
    else the installed one. That is a menu item running an XBE whose title
    id matches: the id the game folder scan stored (`ID`), else the XBE's
    own certificate. A certificate's alternate title ids count too, so a
    game also starts for another region's or edition's id it answers to.
    Not found: a message to install the game or insert its disc.
  * **The invite:** left where the game's Xbox Live library reads it, as
    the MS dashboard does: cache type 8 (`E:\CACHE\LocalCache08.bin`). The
    record is the friend's `XONLINE_FRIEND`, the accepting user, the time
    and the signed-in users. The file is one 512-byte sector signed with
    the Xbox's hard disk key, `XcHMAC(XboxHDKey)`, first 12 bytes. The
    game's `XOnlineFriendsGetAcceptedGameInvite` takes it if it's for its
    title id and under 15 minutes old, then deletes it.
  * **Then:** the dash signs out, and the game signs in itself.

  Updates and downloaded content keep the game's title id: they live in
  `E:\TDATA\<title id>` (an Xbox Live update's XBE in `$u`). The base
  game is started and loads them itself, as it would from the MS dashboard.
* **Y:** asks someone to be a friend, by gamertag, with the keyboard.
* **B:** goes back to the list.

### Notices

New things show for five seconds in a box at the bottom right of any screen
(`RenderLiveNotice`):

* "<gamertag> signed in to Xbox Live";
* "Game invite from ...";
* "Friend request from ...";
* "... is online";
* "... went offline";
* signing in failing.

The invite, request, online and offline notices play the MS dashboard's own
Live sounds: `Game Invite.wav`, `Friend Request.wav`, `Friend Online.wav`
and `Friend Offline.wav` in `C:\XODash\Audio\LiveNowAudio`. Without those
files, the notices are silent.

## Signing in (CLiveSession)

This is what the MS dashboard's `CLiveAccounts` does, read from its code:

1. **Startup:** `XOnlineStartup`, the first time.
2. **Logon:** `XOnlineLogon` with the account as user 0 and the services 4
   (content), 11 and 8 (feedback).
3. **Every frame** (`CUnleashX::FrameMove`), `XOnlineTaskContinue` on the
   logon task. The first `XONLINE_S_LOGON_CONNECTION_ESTABLISHED`:
   * `XOnlineGetLogonUsers` (user 0's result says whether there's a
     message);
   * `XOnlineNotificationSetState` (online);
   * `XOnlineFriendsStartup` and `XOnlineFriendsEnumerate`;
   * the message of the day: `XOnlineDownloadFile`, service 11,
     `/motd/US/English.txt`, into `E:\TDATA\9e115330\motd.txt`. The MS
     dashboard uses the account's country and the Xbox's language; only
     the US English one is asked for here.
4. **The friends feed:** each `XONLINETASK_S_RESULTS_AVAIL` reads the list
   (`XOnlineFriendsGetLatest`, up to 100) and counts it. If the feed breaks,
   it's started again.
5. **Signing out:** the friends feed is finished, the state cleared, and the
   logon task closed (that's the log off). This also happens before any
   launch (`QuiesceForLaunch`), as the MS dashboard does.

A failure ends the sign-in, with a message for each `XONLINE_E_LOGON_*`
result. When signing in couldn't connect and the Xbox's DNS doesn't find
`macs.xbox.com`, the message says to set the DNS servers of an Xbox Live
service (such as Insignia's) in the network settings.

### Signing in as the dashboard

Xbox Live knows a title by three fields of its XBE certificate: its title
id, version and regions. The library copies them when it starts:
`CXo::Init` reads them from the certificate at `[0x10118]`, at +0x08, +0xAC
and +0xA0.

The MS dashboard (title 0xFFFE0000) is the one the services let sign in.
So, only while `XOnlineStartup` runs, the dash's own certificate in memory
takes the MS dashboard's three fields, then gets its own back. They're read
from `C:\xboxdash.xbe`, `C:\msdash.xbe` or the online dashboard (whichever
is the MS dashboard). Without one, the 5960 values are used: 0xFFFE0000,
0x185EAD00 and 0x7FFFFFFF.

The regions matter as much as the id. The dash's own XBE has the
manufacturing bit (0x80000007), which marks a debug title, and the services
turn debug titles away.

The library's other uses of the certificate aren't called here: title and
dashboard updates, `XOnlineLaunchNewImage`, and content checks. Nothing in
it updates or reboots on its own (`XoUpdate*` is only reached from
`XOnlineLaunchNewImage`).

### Building

The RXDK build links the whole of `libxonline` and the online network
library `libxneto`. `libxneto` is `libxnet` plus the Xbox Live parts:
logon, security association, the key exchange with the servers. FTP, HTTP
and the rest work as before; `xemu_ftp.py` lists the dash's drives with it,
before and after signing in.

The Windows and VC7.1 builds have no Xbox Live. There, signing in says
"This build has no Xbox Live."

## The account store

`src/live/XlAccounts.cpp` keeps the accounts as a retail Xbox does (the
5849 library's `users.cpp`, read from its code). `LiveAccounts.cpp` gives
it the hard disk's config area and the console's hard disk key, and reads
the memory units' metadata.

* **Config sectors:** the config area is the first 24 sectors of the
  disk's partition 0, from byte 8 * 512 (sector n at (n + 8) * 512). Each
  is 512 bytes: the tag 0x79132568, two versions (written 1, never 0),
  492 bytes of data, a checksum at +0x1F8 and 0xAA550000 at +0x1FC. The
  checksum is the ones' complement of the sector's dwords (itself as 0)
  added into 64 bits, the halves then added with the carry.
* **Sector 1:** the machine account. **Sector 3:** the index of the hard
  disk's accounts, 8 entries of a used flag and an 8-byte random IV.
  **Sectors 4 to 11:** one account each.
* **A record** is the first 0x6C bytes of an `XONLINE_USER`: the xuid,
  its flags (kept 0), the gamertag, the options (top nibble kept 0), the
  passcode, the domain, the realm, the key (16 bytes, encrypted), a time
  and an 8-byte signature.
* **Signing:** the HMAC-SHA1 of the first 100 bytes (key in the clear),
  keyed with the console's hard disk key, its first 8 bytes at +0x64; then
  the key encrypted with triple DES in CBC mode, the IV the index entry's
  (the machine account's: a fixed one). The triple DES key is 4 bytes of
  one HMAC of the hard disk key and 20 of another, with DES parity. A
  memory unit's account uses fixed keys instead of the hard disk key, so
  any console reads it.
* **Checking:** the key decrypted, the signature compared, and the xuid
  flags, the options' top nibble and the last byte of the gamertag,
  domain and realm must be 0. A bad record doesn't show, and its slot is
  used for the next account added.
* **Adding:** the same account (by xuid) is replaced, else it goes to the
  first free or bad slot, with a new IV. **Removing** clears only its
  index entry.

Checked in xemu against the MS online dashboard's own code (its library's
`XOnlineGetUsers` and `_XOnlineAddUserToHD`, called through the debugger):
it lists the accounts the dash added, keys and all, and the dash lists
the one it added. Memory units are read; writing one isn't done yet.

## Kerberos

`src/live/XlKerberos.cpp` speaks Xbox Live's Kerberos as the retail
(5849) library does (its `kerberos.cpp`, read from its code). All of it
is RC4-HMAC (encryption type 23).

* **The machine account service.** A console without a machine account
  asks `MACS.XBOXLIVE.COM` for one: an AS-REQ for `<serial>` in realm
  `MACS.XBOX.COM`, keyed with the console's online key (EEPROM setting
  0x102, stored RC4-encrypted with a key made from the hard disk key). The
  reply carries the new machine account (pre-authentication 203: xuid,
  name, domain, realm and key, encrypted with a key made from the request's
  nonce), which goes into config sector 1.
* **Signing the machine on:** an AS-REQ to `AS.XBOXLIVE.COM` as the
  machine account, for `krbtgt/XBOX.COM`.
* **Every AS-REQ** carries the Xbox's pre-authentication, in this order:
  204 (the time, an HMAC of the name, and a hash of both), 206 (the text
  `Xbox Version=1.00.5849.3 Title=0x... TitleVersion=...`, signed), 2 (the
  encrypted timestamp) and 131 (a PAC request); 205 first when the KDC
  asked for an echo. The KDC options are 0x00010000, the client name is of
  type 10 (`name@domain`), till is 2037-09-13 02:48:05, and the nonce is a
  signed 32-bit INTEGER (one with the top bit set is negative: the retail
  library drops a reply that writes it as a positive number).
* **The reply's** encrypted part is decrypted with key usage 8, and must
  carry a nonce that was sent.
* **The ticket for the security gateway:** a TGS-REQ to `TGS.XBOXLIVE.COM`
  for `sg/S<n>` in realm `XBOX.COM`, with the services wanted. Its
  pre-authentication: 201 (the service request, 108 bytes: version 1 and
  size 0x6C, the library's version 1.0 build 5849 QFE 3, the title's id,
  version and regions, the users' xuids, then the services: a count and
  12 ids; encrypted, usage 1201, with a key made from the session key and
  the nonce), 206 (the client version, keyed with the session key and the
  nonce), 1 (the AP-REQ: the ticket-granting ticket and an authenticator
  with an MD5 checksum of the request body, encrypted with the session key,
  usage 7; its sequence number is the nonce again, unsigned there) and 131
  (no PAC).
* **The TGS-REP** must carry pre-authentication 202, the service addresses
  (224 bytes, usage 1202): the result, each user's result and flags, the
  bandwidth limit, the security gateway's address (+72), and each
  service's id, result and port (+80, 12 bytes each). The online
  dashboard then starts the key exchange with that gateway (UDP port
  3074).

Checked in xemu: the dash's client rebuilds the MS online dashboard's own
requests (captured with a stand-in KDC on the PC answering it) from their
time, nonce and random bytes, with the console's keys, byte for byte: the
machine account service request and the machine's sign-in
(`livekerbcheck`; nothing is sent), and its TGS-REQ (checked on the PC,
with the session key the stand-in gave it). The stand-in's replies, built
the same way, are accepted by the online dashboard, which saves the machine
account, gets its gateway ticket and starts the key exchange.

## The security gateway

`src/live/XlSecure.cpp` makes the secure connection to Xbox Live's
security gateway as the retail library does (its `ip.cpp`, read from its
code). Everything goes over UDP to the gateway's port 3074; each packet
starts with a 32-bit SPI, 0 for the key exchange.

* **The key exchange.** The Xbox sends tagged elements: its header
  (0x5802: its SPI and an 8-byte nonce), its Diffie-Hellman value (0x5880;
  Oakley group 1, 768 bits, written little-endian), the AP-REQ for the
  gateway's ticket (0x5882; its checksum, of type -131, is the HMAC-SHA1
  of the header and the value keyed with the ticket's session key) and
  padding (0x5886) to 1336 bytes. The gateway answers with its header
  (0x5803: its SPI and nonce, whether it's DES or triple DES, and 32 bytes
  of settings encrypted with the new keys), its value, a block of settings
  for the logon's gateway (0x5887) and last an AP-REP (0x5883) whose subkey
  is the HMAC of everything before it.
* **The keys:** five HMAC-SHA1 rounds over the shared secret and the two
  nonces, keyed with the session key, give each direction an HMAC key, a
  triple DES key and an IV seed.
* **XSP packets:** the SPI (its low byte says what kind of packet and how
  much padding), the body in triple DES (CBC, the IV made from the
  sequence number), then the sequence number's low 16 bits and a 10-byte
  HMAC. The gateway's own messages (kind 0) are a type and a length; the
  Xbox starts with 0x5301 and waits for the gateway's first packet. Other
  kinds carry TCP and UDP with their headers compressed (still to do).

Checked against the MS online dashboard in xemu, with a stand-in gateway
on the PC: the dash's client rebuilds its key exchange request byte for
byte, derives the same keys, and opens and re-seals its secure packets;
the stand-in's answers, built the same way, sign the online dashboard in
(it goes on to New Account's first page, and opens TCP connections to the
account service through the gateway).

## What's still the online dashboard's

New Account, Recover Account, Voice Chat, Messages and Account Management
still open the MS online dashboard, which does them itself.

* **The account pages** (sign-up, recovery, passcode, account settings,
  billing, subscriptions) and the message viewer: the online dashboard
  doesn't use the Xbox Live library for these. It sends its own binary
  requests to the account service (`/xuacs/*.ashx`, service 5) through the
  signed-in connection. They change the account on the service; a new
  passcode, for one, re-keys it. Their requests are written down in
  [XBOX_LIVE_ACCOUNTS.md](XBOX_LIVE_ACCOUNTS.md), but the way they're sent
  couldn't be checked without an Xbox Live service to test against, and a
  wrong request could damage a real account. So they aren't redone here
  yet.
* **Voice chat** needs a Communicator (an XVoice codec, peer sessions,
  voice messages), which xemu doesn't have.

## The online dashboard

Voice chat, messages, account management, a new account, recovering an
account, the network settings and the main menu are pages of the MS online
dashboard, `C:\XODash\xonlinedash.xbe`. It comes with the MS dashboard's
Xbox Live update (5960).

The screen reboots into it the way the MS dashboard does, signing out first:
`XWriteTitleInfoAndReboot("xonlinedash.xbe",
"\Device\Harddisk0\Partition2\XODash", 1, 0xFFFE0000, launch data)`.
Without that file, choosing one says so instead.

The launch data (`SOnlineDashLaunch`, 0xC00 bytes, launch data type 1) is
what the MS dashboard's `CLiveAccounts::LaunchEntryPoint` writes:

| Offset | Field |
|---|---|
| +0x00 | the page (below) |
| +0x04 | context (0) |
| +0x08 | parameter 1 (0) |
| +0x0C | parameter 2 (0) |
| +0x10 | where the account is in the launch data: 0x1C, or 0 for none |
| +0x14 | the controller port (an account on a memory unit: the unit's) |
| +0x18 | 1: the online dashboard asks for the account's passcode |
| +0x1C | the account (`XONLINE_USER`, 0x70 bytes) |

The passcode flag is 0 for the account signed in here, since its passcode
was entered already, as the MS dashboard does.

| Page | Code | Opens |
|---|---|---|
| main menu | 0x0C | the online dashboard's main menu |
| FRIENDS | 0x0D | the friends list, signed in |
| VOICE CHAT | 0x0E | voice chat, signed in |
| MESSAGE VIEWER | 0x0F | messages, signed in |
| ACCOUNT MANAGEMENT | 0x10 | the account's options, signed in |
| NEW ACCOUNT | 0x11 | sign-up |
| ACCOUNT RECOVERY | 0x12 | recovering an account |
| TROUBLE SHOOTER | 0x13 | the network settings and test |

### Coming back

Leaving the online dashboard reboots into `C:\xboxdash.xbe` with the same
kind of launch data:

* the page it was opened on;
* for an account's pages, the account it signed in (at +0x1C).

So the return only comes back here when UnleashX is the Xbox's dashboard
(`C:\xboxdash.xbe`); otherwise it goes to the MS dashboard. When it does
come back, UnleashX starts on the Xbox Live screen with that account
selected (`BackFromOnlineDash`, at the end of `CUnleashX::Initialize`).

## Testing

In xemu (`tools/xemu_test.py`; `--net` gives it a network through this PC's
connection, with the FTP server at this PC's port 2122):

| Test | What it covers |
|---|---|
| `tests/xemu/xboxlive.txt` | the screen's entries, the launch data for each kind of entry, the return |
| `tests/xemu/xboxlive_ui.txt` | an account's menu and the passcode box through the buttons; with `livefake`, a signed-in account's status, friends and a friend's options (nothing is sent) |
| `tests/xemu/xboxlive_signin.txt` (`--net`) | a wrong passcode refused before anything is sent; Xbox Live started and signing in run to its end, which without a service fails cleanly ("Xbox Live isn't found...") |
| `tests/xemu/xboxlive_go.txt` | a real reboot into the online dashboard's friends list, to watch it start |
| `tests/xemu/network.txt` (`--net`) | the Network page: DNS Servers set to Manual with two servers, Test Connection, and the saved settings signed (`netconfig`) |

Signing in for real needs an Xbox Live service: its DNS servers in the
network settings, the console registered with it, and an account of it.
That hasn't been tried yet.

The test commands (`xboxlive`, `livelaunch`, `livego`, `livereturn`,
`livesignin`, `livestatus`, `livesignout`, `livefake`, `dns`, `netconfig`,
`settingspage`, `settingsselect`, `settingsvalue`) are described in
`src/app/TestScript.cpp`.
