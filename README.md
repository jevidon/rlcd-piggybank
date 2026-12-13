# RLCD Piggybank

**A piggy bank for bitcoin: it sits on a shelf and shows how much is in it.**

<p align="center">
  <img src="docs/images/case-truffle.png" width="720" alt="A white pig-shaped case with rounded ears and a grey bitcoin coin on its back, standing in a grey base, with a reflective LCD in its side showing a balance of $17.28, 12,345 sats, and the bitcoin price beneath">
</p>

Piggybank is firmware for the Waveshare ESP32-S3-RLCD-4.2, a small Wi-Fi board with a 4.2-inch reflective LCD. You give it the public keys of your wallets. It adds up what they hold and keeps the total on a screen that reads like paper, needs no backlight and holds its picture while the device sleeps. Everything is looked up on your own mempool instance and Liquid node, so no outside service learns which addresses are yours.

- **Watch-only.** The device holds public keys and addresses, never private keys. It can see balances and can never spend.
- **Your own nodes.** Balances come from your self-hosted mempool instance, and Liquid balances from your own Elements node. The only request to a public service is a daily USD to NZD rate, and only if you show amounts in NZD (the clock's time server aside).
- **Bitcoin and Liquid, up to six wallets.** Paste a descriptor, an xpub, a single address or a Liquid `ct(...)` descriptor; the device works out which it is and adds them into one total.
- **Five faces.** Balance, Savings goal, Deposit QR, Details and Price, in sats, BTC, USD or NZD. A button steps through them.
- **Runs on a battery.** On an 18650 cell it sleeps between refreshes with the picture still showing, and wakes on a timer or a button press. How long a charge lasts has not been measured yet.
- **Set up from a browser.** The device serves its own dashboard on your network. There is no app, no account and no cloud.

## What it looks like

Every figure in these pictures is made-up sample data.

### The display

The panel is 400 × 300 pixels in two colours. These are the five faces exactly as the firmware draws them.

| Balance | Savings goal |
|:-:|:-:|
| <img src="docs/images/display-balance.png" width="400" alt="Balance face: $17.28 in large figures, 12,345 sats beneath, and the bitcoin price below a rule"> | <img src="docs/images/display-goal.png" width="400" alt="Savings goal face: a piggy bank drawing beside a progress bar at 12.3% of a goal"> |
| **Deposit QR** | **Details** |
| <img src="docs/images/display-deposit.png" width="400" alt="Deposit face: a QR code beside the wallet's next receive address"> | <img src="docs/images/display-stats.png" width="400" alt="Details face: balance, sats, coin count, unconfirmed amount, price and fee rate as a list"> |
| **Price** | |
| <img src="docs/images/display-price.png" width="400" alt="Price face: the bitcoin price in large figures with the balance small beneath"> | The Price face is the Balance face turned round, so one button press flips between what you have and what it is worth. |

### The dashboard

The device serves this page itself. The Overview shows what is on the display, each wallet's amount and every coin found. These pictures come from the on-computer emulator in `tests/host/`, which runs the firmware's own web server against a stand-in mempool server.

<p align="center">
  <img src="docs/images/dashboard-overview.png" width="800" alt="Dashboard Overview tab: a live copy of the display, a total of 2,199,458 sats across three wallets, and a table of the coins found">
</p>

| Wallet tab | Display tab |
|:-:|:-:|
| <img src="docs/images/dashboard-wallet.png" width="400" alt="Wallet tab: three wallets with their amounts, the gap limit and the savings goal"> | <img src="docs/images/dashboard-display.png" width="400" alt="Display tab: face picker, layout, price and battery settings"> |

### The case

The picture at the top is "Truffle", a 3D-printable pig-shaped case, rendered from its CAD model with the firmware's Balance face on the screen. The coin on its back is the button that changes faces, and the pig leans back in its base so the screen tilts up toward you. It prints as seven parts, each under four hours on a Prusa i3 MK3, and needs four M2.5 × 8 mm screws. None of it has been printed yet.

The print files and instructions are in [`case/`](case/README.md): STLs for every part, print settings, a 16-minute test ring to print first, and how to put it together. The design itself is editable there too.

Truffle was picked from five early concepts: Truffle, Vault (a toy safe), Mint (a giant coin), Pennybot (a robot) and Ledger (a desk wedge). The [case concepts page](https://jevidon.github.io/rlcd-piggybank/case-concepts.html) shows each one in 3D, to turn round and try in the library's filament colours, with the measured board drawn to scale. Its print estimates are from before the final design, which is why Truffle shows a 5-hour print there. The page is a single file, [`docs/case-concepts.html`](docs/case-concepts.html), that also works opened straight from a download.

## How it works

1. On the Wallet tab you add wallets one at a time, up to six. Paste whatever you have into one box; the device works out what it is and says so: a watch-only descriptor or bare xpub/ypub/zpub ("Bitcoin wallet, native SegWit"), a single Bitcoin address ("Single Bitcoin address"), or a Liquid `ct(...)` descriptor ("Liquid wallet"). If it is none of these, or has a typo, it says what is wrong.
2. For a wallet, the device derives receive and change addresses itself (BIP32 public derivation) and asks your mempool instance about each address until it has seen the gap limit of unused ones in a row. A single address is one lookup.
3. It adds up the unspent outputs of each wallet, adds the wallets together and draws the screen, then repeats on the refresh interval.

Supported:

- Bitcoin wallets: single-key `wpkh`, `tr`, `sh(wpkh)` and `pkh` descriptors, or a bare xpub/ypub/zpub (tpub/upub/vpub on testnet). Multisig is not supported.
- Single Bitcoin addresses of every standard type: `1...`, `3...`, `bc1q...` (including P2WSH) and `bc1p...`, and their testnet forms. The device checks the address's built-in checksum before saving it. A `bitcoin:` payment link or an `addr(...)` descriptor works too.
- Liquid wallets: `ct(slip77(...),elwpkh(...))` and `ct(slip77(...),elsh(wpkh(...)))` with an xpub and `/<0;1>/*`, the form Bull Bitcoin exports. Their L-BTC counts 1:1 with BTC in the total. They need your own Liquid node (see [Liquid](#liquid) below). Other shapes are refused with the reason (Taproot, multisig, elip151 or plain blinding keys, a single key).

### Several wallets

- The balance and savings-goal faces show the total. The goal is measured against the total.
- The Details face lists each wallet and its amount under the total when there is more than one. A wallet whose last check failed shows its last good amount with an OLD tag.
- The deposit face shows the address of the first wallet in the list that has one (a wallet's next unused receive address, or a single address itself), and names that wallet when there are several. Reorder the list to choose.
- With one wallet the top bar shows its name, exactly as before. With several it shows the device name.
- Each wallet is checked on its own. Adding or changing one checks that one straight away and leaves the others alone; renaming or reordering checks nothing. Changing the gap limit or the server checks them all again.
- If one wallet cannot be checked, its last good numbers stay in the total, it is marked "Not updated" with the reason, the bottom bar of the display names it, and the device tries it again a minute later.
- After a start (power on, reset, or a wake from sleep) nothing is called a failure before it has failed (0.5.2): while Wi-Fi is still joining, the bottom bar says CONNECTING TO WI-FI, and from Wi-Fi up until every wallet has been checked, REFRESHING, each with LAST and the time of the numbers on show, which stay. Only then does it say UPDATED, or what failed (NO WI-FI once a join has failed four times or taken 20 seconds; a join usually takes 3 to 7). With nothing remembered, the first-sync screen says CONNECTING TO WI-FI, then CONNECTING TO NODE or CHECKING ADDRESS n OF m. The dashboard's pill says Connecting to Wi-Fi and Refreshing at the same moments. A picture left on the panel while it sleeps is never one of these.
- Gap limit, change addresses, unconfirmed deposits and the savings goal apply to all wallets. With the Mempool tab's network on "Match each wallet", mainnet and testnet wallets each go to the right server; set to one network, a wallet on the other network says so instead of being checked.

Your mempool instance needs address lookups, which means an Electrum or Esplora backend (`MEMPOOL_BACKEND=electrum` or `esplora`). An Electrum backend can take many seconds for an address with a long history, so the device waits up to 25 seconds for each answer.

## Amounts and fiat

The Display tab's *Amounts in* can be sats, BTC, USD or NZD. With USD or NZD the fiat value is the big number and the sats are shown smaller beneath it. Choosing one also sets the fiat value on the Mempool tab to the same currency; choosing a different fiat value there later puts the display back to sats. Until the device has a price it shows sats.

Prices come from your mempool instance (`/api/v1/prices`), which has USD, EUR, GBP, CAD, CHF, AUD and JPY but no NZD. For NZD the device multiplies your instance's USD price by a USD to NZD rate from [Frankfurter](https://frankfurter.dev) (European Central Bank reference rates, no API key): `GET https://api.frankfurter.dev/v1/latest?base=USD&symbols=NZD`. It fetches the rate about once a day and keeps the last good one in flash, so a restart or an outage of the service does not lose it. That daily request is the one lookup the device sends to a public service (the clock's time server aside, which you can also change, on the Device tab). To keep it on your network, run your own Frankfurter and enter its address as the exchange-rate source on the Mempool tab.

## Price and battery

The **Balance** face shows the balance large and the bitcoin price small beneath it; the **Price** face is the same layout turned round, the price large and the balance small, so the KEY button flips between a pair:

| | Balance face | Price face |
|---|---|---|
| Heading (17 px) | `BALANCE IN NZD` (`TOTAL IN NZD` with several wallets; `IN SATS`, `IN BTC`, `IN USD` by *Amounts in*) | `BITCOIN PRICE` (`BITCOIN PRICE IN NZD` when the price is written with a plain `$`) |
| Large readout (bold, up to 96 px) | `$17.28` | `US$80,000` |
| Line beneath (22 px) | `12,345 SATS` under a fiat amount, `≈ NZ$17.28` under sats or BTC when there is a price; then `INCLUDES … UNCONFIRMED` (15 px) when that applies | `1,250 SATS PER USD` |
| Under a rule: label (15 px), value (bold 26 px), line (15 px) | `BITCOIN PRICE`, `US$80,000` (`$140,000 NZD` when the price is in the amounts' own dollars), `1,250 SATS PER USD` | `BALANCE` or `TOTAL`, `$17.28 NZD`, `12,345 SATS` (or `≈ NZ$17.28`) |

The price on both faces is in the currency chosen under *Price in*, whatever *Price shows as* is set to. Until the device has a price, the Balance face shows the balance alone and the Price face says NOT KNOWN YET. *Hide amounts* hides the balance, not the price.

The Display tab's *Price and battery* settings put the price on the other faces too (all apply at once, like the rest of that tab):

- **Price shows as**: Off (the default), Bitcoin price, Sats per dollar, or Both. Sats per dollar is 100,000,000 divided by the price, rounded to whole sats, and is written with the currency's code: `1,250 SATS PER USD`, `714 SATS PER NZD`.
- **Price in**: US dollar (the default), or Same as amounts: the fiat currency set on the Mempool tab (US dollars when fiat is off).
- **Show it in** (Savings goal, Deposit QR and Details faces; not the Balance and Price faces, which show the price themselves):
  - *Bottom bar*: in place of the block height, `BTC US$80,000`. While a wallet is not updated or a node cannot be reached, the bar's message shows instead.
  - *Line under the balance*: `1 BTC = US$80,000  ·  1,250 SATS PER USD` under the progress on the Savings goal face.
  - *Info strip*: a row of cells above the bottom bar, a label over each value: BTC PRICE, SATS PER USD, and BATTERY when the battery is shown (its icon, with the percentage if chosen; the battery then leaves the top bar). Not on the Deposit QR face, which needs the room for its code.
  - *Top bar*: rounded to three figures, `US$80.0K`, beside the Wi-Fi bars.
- **Battery**: Off, Icon (the default, as before) or Icon and percentage. Drawn only when *Running on* (Device tab) is Battery. The percentage is estimated from the battery voltage on a curve measured on this board over one discharge (0.5.3): 4.06 V full, 4.00 V about 85%, 3.60 V about 28%, 3.45 V about 5% (where it stops updating), 3.30 V empty. Before 0.5.3 it was a straight line from 3.0 V to 4.12 V, which showed 39% at the point where it stops updating.

The KEY button's face cycle is Balance, Savings goal, Deposit QR, Details, Price.

The price comes from the same `/api/v1/prices` answer as the fiat value, which carries the US dollar price whatever currency is chosen, so it costs no extra request. With fiat value off, the device asks your mempool instance for the price only while something on the display shows it, which includes the Balance and Price faces.

How the currency is written: a price in the amounts' own currency is written the way the amounts are (`$140,000` beside `$17.28 NZD`, `NZ$140,000` beside `≈ NZ$17.28`); a US dollar price is written `US$80,000` whenever the panel shows amounts in another currency or no fiat amounts at all, and `$80,000` only beside US dollar amounts. Where a plain `$` stands alone, the heading or a code after it says which dollar.

Where it is tight, the panel shortens or leaves things out, least important first:

| Where | What gives way |
|---|---|
| Bottom bar, Both | If both do not fit beside the time: `1,250 SATS PER USD` becomes `1,250 SATS/USD`; then `UPDATED 10:57` becomes `10:57`; then sats per dollar is left out. With prices up to seven figures and the 12-hour clock, both fit in full. |
| Bottom bar, Sats per dollar | `1,250 SATS PER USD` becomes `1,250 SATS/USD` if needed. |
| Line under the balance, Both | Two lines, the price over sats per dollar, as the text beside the pig is narrow. |
| Top bar | Each form is tried at 18 px, then 16 px. Both: `US$80.0K · 1,250/USD`, else the price alone. Sats per dollar: `1,250 SATS/USD`, else `1,250/USD`. The first that leaves the whole wallet name (or 120 px of a longer one, about 13 letters) is used; otherwise the shortest at 16 px, and the name is shortened to fit. A long wallet name is shortened. |
| Info strip | The label `SATS PER USD` becomes `SATS/USD` if its cell is too narrow (three cells across 400 px leave room for the full label); a value too wide at 22 px is drawn smaller, down to 18 px, then as `US$1.25M`. |
| Balance and Price faces | The large readout gets smaller to fit the width (`$1,234,568.09` at 74 px); the value under the rule likewise. |

The panel is used in landscape, 400 × 300, only (since 0.4.2); *Turn upside down* on the Display tab is for mounting it the other way round. Settings saved by earlier firmware that say portrait load as landscape, with nothing else changed.

Nothing is drawn smaller than the 12 px the faces already use. `tests/host/run.sh render DIR` draws every combination and checks that no text leaves the screen or comes within 2 px of anything else.

## Sleeping on battery

On battery the device can sleep between refreshes (0.5.0). It is off until you turn on **Device → Sleep between refreshes on battery** with **Running on** set to Battery; until then everything behaves as before.

- Between refreshes the chip and Wi-Fi are in deep sleep and the display keeps showing the last picture (the panel stays powered in its low power mode).
- It wakes on the **Refresh on battery every** interval (15 minutes to 12 hours, an hour by default): it joins Wi-Fi straight to the access point it used last time, checks every wallet and the price as usual, redraws once and sleeps again. A refresh may stay awake 90 seconds (3 minutes with a Liquid wallet, whose node scan takes a while); it goes back to sleep early only once every wallet has a result from this wake (it worked or not) and the price was asked for. If Wi-Fi or a server cannot be reached by then, the last numbers stay, and every wallet not checked on this wake is marked not updated: the bottom bar says NO WI-FI or *wallet* NOT UPDATED with the time of the last good numbers (0.5.1). It then sleeps until the next interval rather than retrying on battery. The clock is set from the time server about once a day; it keeps running through the sleep.
- **KEY or BOOT, short press**: shows the next face (or turns *Hide amounts* on or off, or refreshes, as the KEY button setting says) from the remembered numbers, without joining Wi-Fi, and sleeps again.
- **KEY or BOOT, held two seconds**: refreshes and keeps the dashboard reachable for 5 minutes; the bottom bar says until when. Using the dashboard keeps it open; the Device tab has *Keep awake 30 more minutes*. A page that is only left open does not keep it awake for ever (0.5.2): what the page asks for on its own every few seconds keeps the device awake at most 15 minutes after the last deliberate act (loading the page, saving, a test, *Refresh now*, a reset or a two-second hold), and the Device tab says when it will sleep; *Keep awake* is kept in full. On a wake that runs as a refresh (the timer, or a short press with KEY set to refresh) it does not keep the device awake at all: the refresh ends as if no page were open, unless something deliberate is done on the page meanwhile. Once it sleeps, the page says Asleep, takes the new numbers when the device wakes to refresh, and holding KEY for two seconds wakes it for the page; `sleeplog` records a wake ended by the 15 minutes as "dashboard limit".
- **After a reset or power on** it stays awake for 5 minutes before the first sleep, so the dashboard and USB flashing are always reachable by pressing reset.
- **USB from a computer** keeps it awake, exactly as before. The board cannot tell a plain USB charger or power bank from the battery (nothing on it tells the chip that USB power is there; a computer is recognised by its USB traffic), so on a charger it still sleeps.
- **Battery**: below about 3.45 V (measured at each wake, before the radio starts; about 5% left) it stops joining Wi-Fi and the bottom bar says BATTERY LOW: NOT UPDATING, and it goes on waking only at the refresh interval to read the battery (0.5.3; 0.5.0 to 0.5.2 woke every minute once low); below about 3.30 V it only wakes every 6 hours to read the battery, and says BATTERY EMPTY. It recovers by itself once charged (3.55 V and 3.45 V), or on a button press. The Device tab shows the readings it keeps at each wake (a week at one an hour) and, after a day on battery, a plain estimate of the days left.
- What survives the sleep: the last results, the face drawn and the battery readings are kept in the chip's RTC memory (no flash wear; lost at power off or reset, when the device simply checks again). The battery readings also go to flash twice a day, and the derived addresses of descriptor wallets once, as the wallet grows, so a wake does not derive them again. The Liquid coin cache and windows were already in flash.
- `python tools/pb.py` console: `sleep 30` sleeps for 30 seconds now, even with USB connected (the USB port drops and comes back). `sleep 30 refresh` (0.5.1) does the same and the wake after it runs exactly as a timer refresh on battery, USB or not and whatever the settings, for that one wake; then it sleeps 5 seconds and wakes awake, and `pb.py` prints the record. `sleeplog` lists the last wakes: cause, time asleep, battery, when Wi-Fi joined, when it drew, how long it stayed awake, the wallets checked (worked, failed, not checked) and how the wake ended (done, cut by the time limit, nothing checked, and so on); then the log lines of the last refresh or face wake, kept through the sleep, each with the milliseconds since that wake.

How much current the board draws asleep has not been measured. Parts of it cannot be switched off from the firmware: the 3.3 V converter (TPS63020) has its power-save input tied high on this board, which per its datasheet disables power-save mode; the 3.3 V regulator for the audio parts (RT9193) is always on; and the battery voltage divider (200 kΩ + 100 kΩ) draws about 14 µA. The humidity sensor (SHTC3) is put to sleep; the speaker amplifier is off (its enable pin is pulled down); the codec and microphone chips are left as they power up.

## First-time setup

1. Power the board. With no Wi-Fi saved it starts its own network, `Piggybank-XXXX`, and shows a QR code for it.
2. Join that network and open `http://192.168.4.1`.
3. On the **Device** tab enter your Wi-Fi details and save. The device joins your network.
4. Open `http://piggybank.local` (or the IP address shown on the display).
5. **Mempool** tab: enter your server address and press *Test connection*.
6. **Wallet** tab: *Add a wallet or address*, paste the descriptor (or an address), check the three addresses against your wallet, and add it. Repeat for each wallet.

Buttons: a short press of KEY (or BOOT) does the action chosen on the Display tab. Holding it for two seconds refreshes the balance.

## Liquid

Amounts on Liquid are hidden in the chain. The device reads them the way a Liquid wallet does, without handing anything secret to anyone:

1. It asks your Elements Core node `scantxoutset` for the unspent coins on the wallet's addresses. It sends the plain `wpkh(xpub/0/*)` and `/1/*` descriptors (Elements Core knows nothing of `ct()` or `slip77`). The wallet's master blinding key never leaves the device.
2. For each coin it has not seen before it fetches the transaction (`getblockhash`, then `getrawtransaction` with that block), checks it is the transaction and script it asked for, and opens the amount on the device with the wallet's SLIP-77 blinding key.
3. It adds up the L-BTC. Coins in other Liquid assets are left out. A coin it cannot read (a pruned block, a transaction over 500 KB, a proof that does not open with the wallet's key) is not counted, and the wallet is marked **Incomplete** with the reason rather than showing a smaller total silently.

What each coin turned out to be is remembered by its outpoint, in memory (up to 512) and in flash (up to 128, about 7.5 KB), so each coin is opened once even across restarts. A coin that disappears from the scan was spent and is forgotten.

The scan covers addresses 0 to 999 on each chain. When a coin sits within 200 of the end, the window grows to that coin's index plus 1000 and the wallet is scanned again; the window is kept in flash. Each scan walks the node's whole set of unspent coins, so the device checks a Liquid wallet at most every 5 minutes (Refresh now does not wait), one wallet at a time, in the background: a slow node never holds up the Bitcoin wallets or the dashboard. It allows the node 10 minutes for a scan. If another scan is already running on the node (only one can, node-wide), the device waits for it, asking every 10 seconds for up to 5 minutes; it never aborts someone else's scan.

This way of asking sees confirmed coins only: a new Liquid deposit shows after its block (about a minute), and a spend shows once confirmed.

### What the Liquid node needs

Enter it on the **Mempool** tab under *Liquid node* (address, username, password; *Test Liquid node* checks each call the scan uses). The password is kept on the device and never shown or sent back. In `elements.conf`:

```
prune=0                      # the device reads old coins from their blocks; txindex is not needed
rpcbind=<the node's address on your network>
rpcallowip=<your network, for example 192.0.2.0/24>
rpcauth=piggy:<salt and hash from rpcauth.py>
rpcwhitelist=piggy:getblockchaininfo,scantxoutset,getblockhash,getrawtransaction
```

Once any `rpcwhitelist` is set, Elements refuses every user without one, so whitelist your own user too or add `rpcwhitelistdefault=0`. No wallet is needed on the node. Leave `rpcserialversion` at its default. The device speaks JSON-RPC 1.0 over HTTP with basic auth (port 7041 for Liquid).

The calls and answers the device relies on are written up in `docs/liquid-elements-rpc.md`. They were read from Elements 23.3.4's source and **have not yet been tried against a real node**; every call is logged on the USB console and the dashboard's log (method, HTTP status, size, time; never the password, keys or descriptors) so the first run can be followed. A mempool or Esplora-style Liquid server is not supported in this version.

## Upgrading from 0.1.0

0.1.0 kept one wallet. On the first start of this firmware its descriptor, name and address type become the first wallet in the list, and every other setting carries over unchanged. Nothing is written until you next save a setting, and from then on the settings are stored as a list. The first descriptor in the list is also stored where 0.1.0 looks for it, so installing 0.1.0 again still finds that wallet (0.1.0 ignores the others, and saving a setting under 0.1.0 drops them).

A dashboard page left open from 0.1.0 cannot change the wallet: the device refuses its old single-wallet fields and asks for a reload.

Settings saved by 0.2.0 (the wallet list without a Liquid node) load unchanged too; the Liquid node section starts empty.

Settings saved by 0.1.0, 0.2.0 and 0.3.x load unchanged in 0.4.x, with the price and battery settings at their defaults (price off, US dollar, bottom bar, battery icon), so the panel looks exactly as before until you change them, apart from the Balance face, which 0.4.1 redesigned to pair with the Price face. Older firmware refuses a face it does not know and then skips the rest of the stored settings, so when the Price face is chosen it is stored as `"face":"balance"` with `"face_040":"price"` beside it: going back to 0.3.x shows the Balance face and keeps everything else.

0.4.2 is landscape only. A stored `display.orientation` (`portrait` included) is ignored when settings load, and a page or script that still sends it is not refused; nothing else changes. The setting is no longer saved, so firmware before 0.4.2, if installed again, uses its default, landscape. The copy of the first descriptor kept for 0.1.0 is written as before.

## Build and flash

Needs ESP-IDF v5.5. The commands below assume it is in `~/esp/esp-idf`, with a Python 3.13 shim in `~/esp/pybin`; the serial port name differs from computer to computer.

```sh
export PATH="$HOME/esp/pybin:$PATH"
. ~/esp/esp-idf/export.sh
idf.py build
idf.py -p /dev/cu.usbmodem101 flash
```

After the first flash, later builds can also be installed from the dashboard (Device, Update firmware) using `build/piggybank.bin`.

## USB helper

`tools/pb.py` talks to the device over USB (uses the ESP-IDF Python environment):

```sh
python tools/pb.py state                 # a line per wallet, then the totals
python tools/pb.py screen out.bmp        # save what is on the panel
python tools/pb.py demo on               # sample numbers, for layout work without a wallet
python tools/pb.py set '{"display":{"face":"goal"}}'
python tools/pb.py set '{"display":{"price_show":"both","price_where":"strip"}}'
python tools/pb.py sleep 30              # one 30 s deep sleep, even on USB (0.5.0)
python tools/pb.py sleep 30 refresh      # the same, then a refresh exactly as on battery, and the record (0.5.1)
python tools/pb.py sleeplog              # the last wakes, and the log of the last refresh or face wake
python tools/pb.py log 10                # device log for 10 seconds
```

### Changing wallets from a script

`pb.py set` and `POST /api/config` take the same JSON. Wallets are changed one at a time, by id, so that a page or script working from an old copy of the list cannot undo someone else's change:

| Request | Does |
|---|---|
| `{"source_add":{"label":"Spending","text":"bc1q..."}}` | Adds one; the reply carries its new `id`. The kind is worked out from `text`. |
| `{"source_update":{"id":2,"label":"Pocket money"}}` | Changes only the fields given (`label`, `text`, `script_type`). |
| `{"source_remove":2}` | Removes one. Removing one that is already gone is not an error. |
| `{"source_order":[3,1,2]}` | New order. Refused unless it names exactly the wallets the device has. |
| `{"liquid":{"url":"http://192.0.2.10:7041","rpc_user":"piggy","rpc_pass":"..."}}` | The Liquid node. `rpc_pass` is write-only; `/api/config` shows `has_rpc_pass`. |

A refused change answers HTTP 409 with `"stale": true`; read `/api/config` again and retry. A whole `"sources"` list, or the old `wallet.descriptor` / `wallet.label` / `wallet.script_type` fields, are refused the same way. Text that is not a usable wallet or address is refused with HTTP 400 and the reason. `GET /api/config` lists the wallets under `sources` (each with `id`, `kind`, `label`, `text`, `script_type`); `GET /api/state` has each wallet's result under `sources` and the totals under `balance`.

## Layout

| Path | What |
|---|---|
| `main/source.c` | What pasted text is: wallet descriptor, single address or Liquid wallet |
| `main/btc.c` | Descriptor and address parsing, key derivation, address encoding, self-test against BIP44/49/84/86 vectors |
| `main/mempool.c` | REST client for the mempool instance |
| `main/fx.c` | USD to NZD exchange rate (Frankfurter), cached for a day and kept in flash |
| `main/sync.c` | Checks each wallet on its own (gap-limit scan, or one address), keeps each result, adds them up |
| `main/lsync.c`, `main/elements.c` | Liquid wallets: the scan against the Elements node in the background, the coin cache and window, the JSON-RPC client |
| `main/liquid.c`, `components/secp256k1-zkp/` | Liquid descriptors, confidential addresses, SLIP-77 keys, transaction parsing and unblinding |
| `docs/liquid-elements-rpc.md` | What the device asks an Elements node, and what the node answers |
| `main/faces.c`, `main/gfx.c` | Screens and 1-bit drawing (fonts rasterised on the device) |
| `main/power.c`, `main/power_policy.c`, `main/power_json.c` | Sleeping between refreshes on battery: what each wake does and when to sleep (`power_policy.c`, no hardware in it), carried out in `power.c` |
| `main/st7305.c` | Panel driver |
| `main/net.c` | Wi-Fi, setup network, mDNS, clock |
| `main/web.c`, `main/www/index.html` | Dashboard and JSON API |
| `main/console.c` | USB debug console |
| `tests/host/` | Tests that run the firmware's settings, detection, sync and web code on a computer against stand-in mempool and Elements servers |
| `tests/liquid/` | The Liquid core's own tests: published vectors, real Liquid transactions, a blinding round trip |

## Tests

`tests/host/run.sh` builds `main/source.c`, `btc.c`, `config.c`, `sync.c` and `mempool.c` for the computer (with small stand-ins for the ESP-IDF parts) and runs them against `tests/host/mock_mempool.py`: detection of every kind of pasted text, address checks for every address type, the upgrade from 0.1.0 settings (the fixtures were written by 0.1.0's own code), the source list operations and their refusals, and a multi-wallet sync with exact totals, a failing wallet and a server outage. `SAN=1` adds address and undefined-behaviour checks; `tests/host/run.sh render DIR` also draws every face into `DIR`, every price and battery combination and the Balance and Price faces side by side into `DIR/v040` with contact sheets in `DIR/sheets`, and checks each drawing's layout (the drawing code lists what it drew when built with `GFX_RECORD`, host only). The settings tests also load settings written by 0.2.0's, 0.3.1's and 0.4.2's own code (`fixtures/v020-config.json`, `fixtures/v031-config.json`, `fixtures/v042-config.json`). `test_power` runs every case of the sleep decisions (power source, setting, wake cause, battery level, dashboard window, the time limit on a refresh, and from 0.5.2 the 15-minute limit on a page left open); `test_sleep` checks the wallets, draws every face, keeps the RTC snapshot and the flash in files and starts itself again as a fresh process, which must draw the same pixels before checking anything and then refresh without deriving any address again. `test_refresh` (0.5.1) wakes the same way with one Liquid wallet whose stand-in node takes 3 seconds to scan: the refresh must not count as done before the sync task has prepared the wallet (asked from the middle of that step), before Wi-Fi is up, or before the Liquid result is in, and a wake cut short must draw the wallet as not updated. `test_liquid_sync` adds a Liquid wallet next to Bitcoin ones against `tests/host/mock_elements.py`, a stand-in Elements node serving real transactions blinded to a public test wallet (written by `make_liquid_fixture`): exact totals, the coin cache, the window, spent and new coins, and each failure (wrong password, node still syncing, pruned node, oversized transaction, corrupted proof, a scan already running). `tests/liquid/run.sh` runs the Liquid core's tests; `tests/host/run.sh` runs it too. `tests/page/detect.mjs` checks that the dashboard's own detection agrees with the device's. `tests/host/run.sh emulator [PORT [SETTINGS.json]]` runs the firmware's web server, settings, sync and faces on the computer against the stand-in server, so the dashboard can be tried at `http://127.0.0.1:18780` without a board (start it from `tests/host/fixtures/old-config.json` to see an upgrade; that fixture's dashboard password is `correct horse`). Nothing in the tests talks to a real device or server.

Every extended key, descriptor, blinding key and address in `tests/`, `docs/` and the firmware's self-tests (`main/btc.c`, `main/liquid_vectors.h`) is a published test vector (the BIP32/44/49/84/86 "abandon … about" wallet, BIP173, ELIP-150, SLIP-77 and libwally vectors), a deliberately corrupted copy of one, a made-up address built from a fixed byte pattern, or public Liquid chain data fetched by `tests/liquid/fetch_txs.py`. None of them is anyone's wallet. The wallet names, amounts and addresses in the settings fixtures and drawings are samples.

## Not in this version

- Faces that change by themselves (rotating faces).
- Multisig and script descriptors.
- Unconfirmed Liquid coins, and Liquid through a mempool or Esplora-style server instead of a node.
- Lightning balances.

Fonts: Barlow Condensed and IBM Plex Mono, both under the SIL Open Font License (see `main/fonts/`). Font rasteriser: `stb_truetype` (public domain).
