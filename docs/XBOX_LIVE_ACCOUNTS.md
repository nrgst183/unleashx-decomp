# Xbox Live account service (notes)

Not implemented yet: these are notes for doing it. See
[XBOX_LIVE.md](XBOX_LIVE.md#whats-still-the-online-dashboards).

The MS online dashboard (5960/5971, `C:\XODash\xonlinedash.xbe`) does its
account pages and its message viewer with its own binary requests. They
aren't calls into the Xbox Live library. Everything below was read from its
code. "Inferred" marks what wasn't confirmed.

RXDK's library has private calls with similar names: `_XOnlineGetTags`,
`_XOnlineReserveName` and `_XOnlineCreateAccount(USER_ACCOUNT_INFO *)`.
Their arguments don't match the online dashboard's requests, so they're
not the way to reproduce it.

## Requests

### Transport

* **Where they go:** the account service, service id 5, as POSTs to
  `/xuacs/<name>.ashx` through the signed-in connection (the security
  gateway). The online dashboard has one table of them, each with a URL.
* **The open question:** whether `XOnlineUploadFromMemory(5, url, ...)`, or
  the library's `UploadFromMemoryInternal`, sends exactly the same request,
  authentication headers included. That's inferred, not checked.

### Body encoding

* `xuid`: the 8-byte user id of the signed-in user.
* `machineid`: 8 bytes, from `_XOnlineGetMachineID`.
* A string: a WORD byte length, then UTF-8 text, packed without padding.

### Signing in first

* **New account, recovery, postal lookup and subscription codes:** the
  machine alone, no users. `XOnlineLogon` with services 4, 5, 11 and 20.
* **Everything for one account:** that account signed in, with services 4,
  5, 11, 9, 6, 8, 15, 18 and 20.

### Server documents

These are downloaded with `XOnlineDownloadToMemory(11, path, ...)`:

| Path | What it is |
|---|---|
| `/Country/<lang>/CountryMaster2.INX` | the countries |
| `/<country>/CountryInfo2.INX` | each country's billing rules |
| `/<country>/TermsOfUse.ini`, `CodeOfConduct.ini`, `PrivacyStatement.ini`, `RefundInfo.ini` | the policies |
| `/HeidiDashLocalization/<lang>` | localization |

### Endpoints

| Use | Endpoint |
|---|---|
| Reserve a gamertag | `reservename` |
| Create an account | `createowneracct` |
| Billing details | `getpaymentinfo`, `setpaymentinfo`, `verifybillingpin` |
| Account settings | `setusersettings` |
| Passcode | `setuserpin` |
| Subscription codes | `verifyvoucher`, `verifyvouchergetoffer` |
| Recovery | `restoreaccount` |
| Name change | `changegamertag` |
| Terms of use | `accepttou` |
| Account notices | `troubleshootaccount` |
| Subscriptions | `getsubscriptionstatus`, `clearsubscriptions`, `EnumerateEligible`, `RenewSubscription` |
| Lockouts | `getlockoutinfo` |
| Address lookup | `getpostalcode` |

Prices are under `/xbos/` (`OfferingDetails[NoUser].ashx`,
`OfferingCancel.ashx`), and name checks are at `/xbos/verifynickname.ashx`.

## New account

### Screens

1. Welcome.
2. Billing country.
3. The gamertag (keyboard), the date of birth, and the Terms of Use, Code
   of Conduct and Privacy Statement to accept.
4. If the name is taken, the suggested names.
5. The subscription code.
6. The price, then the refund information.
7. Billing: the payment method, cardholder, card number, expiry, country,
   address (with a postal-code lookup) and phone.
8. Opt-ins: Microsoft, partners.
9. "Create account?"
10. Done, then the account's settings (voice, purchases, shared content)
    and an optional passcode.

### Reserving the name

The request is `machineid`, BYTE country, WORD 5 (the most suggestions),
then string gamertag.

The reply is WORD count, then count names, each a WORD length and UTF-8 (16
characters at most):
* count 0: the name was reserved;
* otherwise the name is taken, and these are suggestions.

### The subscription code

1. `verifyvoucher`: BYTE country, then string code.
2. `verifyvouchergetoffer` (the same request), which returns an 8-byte
   offer id.
3. `OfferingDetailsNoUser` with that id, for the price text.

### Creating the account

The request:

| Offset | Field |
|---|---|
| +0 | `machineid` |
| +8 | 4 bytes, 0 |
| +12 | 8 bytes, inferred to be the date of birth (FILETIME) |
| +20 | BYTE Microsoft opt-in |
| +21 | BYTE partner opt-in |
| +22 | BYTE country |
| +23 | WORD language |
| +25 | BYTE card type |
| +26 | card expiry (FILETIME) |
| +34… | strings: the gamertag, then the account info's strings in the order of the table below (first name through the subscription code) |

The reply, up to 580 bytes, has `xuid` (8) at +0, the account key (16) at
+8, the domain (20) at +24 and the realm (24) at +44. The account is made
from it (`XONLINE_USER`):

| `XONLINE_USER` offset | From |
|---|---|
| +0x00 | xuid |
| +0x0C | gamertag |
| +0x24 | domain |
| +0x38 | realm |
| +0x50 | key |
| +0x60 | a timestamp |
| +0x1C / +0x20 | the passcode, if one was chosen: the passcode option (0x1) set, the passcode bytes stored |

It's then stored with `_XOnlineAddUserToHD`.

### The account info

These are the fields of the online dashboard's account info, 0x8DC bytes.
All strings are WCHAR; the field names are inferred.

| Offset | Field | Size (characters) |
|---|---|---|
| 0 | first name | 64 |
| 128 | last name | 64 |
| 256 | street 1 | 128 |
| 512 | street 2 | 128 |
| 768 | street 3 | 128 |
| 1024 | city | 64 |
| 1152 | state | 64 |
| 1280 | country | (BYTE) |
| 1282 | postal code | 16 |
| 1314 | phone prefix | 12 |
| 1338 | phone number | 12 |
| 1362 | phone extension | 12 |
| 1386 | cardholder | 64 |
| 1514 | card type | (BYTE) |
| 1516 | card number | 24 |
| 1564 | card expiry | (FILETIME) |
| 1572 | email | 129 |
| 1830 | bank code | 64 |
| 1958 | branch code | 64 |
| 2086 | check digits | 64 |
| 2214 | subscription code | 26 |
| 2266 | Microsoft opt-in | (BYTE) |
| 2267 | partner opt-in | (BYTE) |

## Recovery

* **What's asked:** the gamertag and the billing details. There's no
  Passport sign-in. A passcode is optional.
* **The request:** `restoreaccount` = `machineid`, then strings: gamertag,
  phone prefix, phone number, phone extension, postal code, cardholder,
  card number.
* **The reply:** as for a new account, and the account is stored the same
  way.
* **The warning:** the online dashboard says only the account on this Xbox
  stays valid. Inferred: the service gives it a new key.

## Account management

### Passcode

* **Request:** `setuserpin` = `xuid`.
* **Reply:** a new 16-byte key. The key goes to the account at +0x50,
  the passcode option (0x1) is set or cleared at +0x1C, and the passcode goes to +0x20.
  Then `_XOnlineAddUserToHD`, unless the account came from a memory unit
  (options bit 0x80000000).
* So it's a change on the service, and other copies of the account stop
  working.

### Account settings

* **Request:** `setusersettings` = `xuid`, then WORD (the user flags >> 16).
  The flags are in the account's xuid flags, +8.
* **The bits:**

  | Bit | Means |
  |---|---|
  | 0x10000 | no voice |
  | 0x20000 | no purchases |
  | 0x80000 | no shared or created content |

* **Before it:** `verifybillingpin`, `xuid` and the card's last 4 digits.

### Billing

* `getpaymentinfo`: `xuid`, then a DWORD. The reply fills the account info,
  in the table's order.
* `setpaymentinfo`: `xuid`, DWORD, BYTE country, BYTE card type, FILETIME
  expiry, the two opt-in BYTEs, then 17 strings (first name through check
  digits).

### Subscriptions

* `getsubscriptionstatus` = `xuid`, `machineid`, title id, DWORD 1, DWORD
  language.
* The reply is two 48-byte records: the current subscription and the next.
* `EnumerateEligible` lists renewal offers; `RenewSubscription` renews;
  `clearsubscriptions` cancels.

## Messages

These are Xbox Live's notices to the account (account, billing, policy),
not messages from friends.

1. Sign the account in.
2. `getsubscriptionstatus`. These status bytes each give a notice:

   | Status | Notice |
   |---|---|
   | 4 | cancelled |
   | 3 | expired |
   | 2 | suspended |
   | 0x80 | expired, without violations |

3. `troubleshootaccount` = `xuid`, `machineid`. The 32-byte reply:

   | Offset | Means | Then |
   |---|---|---|
   | +0 | new terms of use | `accepttou` |
   | +4 | a forced name change | `changegamertag` = `machineid`, `xuid`, string new name; the reply is a new key |
   | +8 | suspended until (FILETIME), with a WORD at +16 | |
   | +28 | a billing error code | |

4. `XOnlineMessageEnumerate`, keeping messages of type 7.
5. For each kept message:
   * `XOnlineMessageDetails`, then its property 0x0B81, a string id.
   * The string id is looked up on service 2,
     `/msgserver/getstring.ashx`.
   * The message is shown, then deleted (`XOnlineMessageDelete`).
