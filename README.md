# ESP32-S31 Ethernet sensor relay

Choose one firmware image for the ESP32-S31 Function CoreBoard. Both use
the wired UDP service at `192.168.77.1:5000` by default and accept messages
up to 52 bytes. Changing modes requires flashing the other image.

| Image | Project | Operation |
| --- | --- | --- |
| LTE | Repository root | Configurable server, queued delivery and reconnect |
| Experimental UMTS | [umts/](umts/README.md) | Up to eight requests per lab session. USB control by default or an Ethernet trigger with optional rearming after release |

Use `git submodule update --init` after switching revisions. Both images
build against the pinned [NoModem S31 fork](https://github.com/alphafox02/NoModem/tree/esp32s31).
Keep radio testing on an isolated, attenuated lab setup.

## LTE relay

This app turns the ESP32-S31 Function CoreBoard into a small cellular uplink for a wired device, using
[NoModem](https://github.com/jonathanmuller/NoModem) for the LTE side. Plug a
sensor, a PLC or any small computer into the board's Ethernet port, and it can send short UDP messages to a server
over LTE and get replies back. The device needs no cellular hardware and no changes beyond pointing it at the board.

```
 sensor ──Ethernet──▶ CoreBoard 192.168.77.1:5000 ──LTE──▶ your server :9000
        ◀─────────── replies to the last sender ◀────────
```

> **Lab only.** The relay transmits LTE like the rest of NoModem's connecting apps, so the same rule applies: a
> cabled or shielded setup, a test cell you are allowed to use, and permission to transmit on its frequencies
> ([NoModem's README](https://github.com/jonathanmuller/NoModem#connect-to-a-real-network-lab)). Transmission
> is off unless the build turns it on.

## What it does

- The board's Ethernet side has a fixed address (192.168.77.1 by default) and a DHCP server, so a device that asks
  for an address gets one.
- The device sends UDP datagrams of up to 52 bytes to port 5000. Larger ones are dropped and counted.
- The board forwards each datagram over LTE to the server and port you configure. Replies from that server go back
  to whichever device sent last.
- When the cellular link drops, datagrams wait in a queue in PSRAM (32 by default) until the board signs in again.
  If the queue fills, the oldest datagram is dropped.
- Once a minute the console prints counts: received, forwarded, waiting, dropped and replies, plus the cable and LTE
  state.

## What to expect

The relay carries what NoModem's LTE link can carry: short messages, about one a second at best, with some loss
and a link that re-signs in now and then (see NoModem's [ESP32-S31 page](nomodem/docs/esp32s31.md)). It suits
readings, alarms and small commands. It isn't for web browsing, streaming or anything that needs a steady
connection. If delivery matters, turn on acknowledged delivery (below).

## Build

NoModem comes in as a submodule, so clone with it:

```sh
git clone --recursive https://github.com/alphafox02/nomodem-relay
cd nomodem-relay
. ~/esp/esp-idf-master/export.sh     # the S31 needs ESP-IDF master for now
idf.py --preview set-target esp32s31
idf.py menuconfig                   # "LTE relay": server address and port, wired address, port, queue length
idf.py build
idf.py -p /dev/ttyUSB0 flash
```

That build only listens. For the lab, describe your cell in `nomodem/private/lab_cell/sdkconfig.cell` as in
NoModem's [getting started](nomodem/docs/getting-started.md) guide, then build with `LTE_RELAY_LAB=1`, which also
lets the radio transmit:

```sh
LTE_RELAY_LAB=1 idf.py --preview set-target esp32s31
LTE_RELAY_LAB=1 idf.py build
```

Load the SoftSIM after each reset, as for NoModem's own apps:

```sh
python3 nomodem/scripts/load_sim.py --port /dev/ttyACM0 path/to/profile.txt
```

The relay uses the board's 16 MB PSRAM and its gigabit port (on-chip EMAC and a Motorcomm YT8531 PHY), and leaves
the radio's pads alone.

| Setting | Default | |
|---|---|---|
| `LTE_RELAY_SERVER` | `192.0.2.1` | Server address (IPv4) |
| `LTE_RELAY_SERVER_PORT` | `9000` | Server UDP port |
| `LTE_RELAY_WIRED_ADDRESS` | `192.168.77.1` | Board address on the Ethernet side (/24) |
| `LTE_RELAY_PORT` | `5000` | Port devices send to |
| `LTE_RELAY_QUEUE` | `32` | Datagrams held while LTE is down |
| `LTE_RELAY_ACK` | off | Resend until the server acknowledges |

## Try it

On the wired device (a laptop works):

```sh
echo -n "temp=21.4" | nc -u -w 3 192.168.77.1 5000
```

On the server, anything that answers UDP will do, for example a small echo server on port 9000.

## Lab results

The test used a laptop on the board's Ethernet port as the sensor and a UDP echo server behind a 10 MHz srsRAN lab
cell. The laptop sent a 24-byte numbered reading every 2 seconds for 150 seconds.

| | |
|---|---|
| Readings the board received over Ethernet | 75 of 75 |
| Readings that reached the server over LTE | 52 of 75 |
| Replies back at the laptop | 29-41 (three runs) |
| Round trip | 1.4-3.2 s on average; up to 12 s for readings that waited out a re-sign-in |
| Lowest free internal RAM | 7 KB |

The Ethernet side never dropped a reading, and the queue carried readings across every re-sign-in. Most losses
happen on the cellular side, around the moments the link drops. Replies suffer most, because the board gets a new
address each time it signs in again and a late reply goes to the old one. A server that answers quickly does better.
Use the uplink for data that matters, and treat replies as a bonus.

## Acknowledged delivery

With `LTE_RELAY_ACK` on, what the cellular side loses is sent again. The board puts a 2-byte sequence number (big-endian)
in front of each datagram and keeps it until the server answers with a datagram that starts with the same 2 bytes;
whatever follows those 2 bytes goes back to the sensor. Unanswered datagrams are sent again after 4 seconds and after
every new sign-in, up to four at a time. An echo server already answers correctly. The server sees some datagrams
more than once, so it should use the number to drop repeats, and sensor datagrams can be 50 bytes at most.

In the same lab test, all 75 readings reached the server in both runs, against 51-52 without acknowledgements. The
price is time: readings queue behind the ones being sent again, so the average round trip grew to 13-19 s.

## Memory

Internal RAM is tight on the S31 with LTE running. The relay keeps it that way by putting the Ethernet buffers, the
network stack's buffers and its own queue in PSRAM, and NoModem keeps the Wi-Fi driver, which only brings the radio
up, to two receive buffers. `sdkconfig.defaults.esp32s31` has the details. Leave Wi-Fi's IRAM options on: with its
code in flash the relay had more free RAM, but the radio's timing slipped and far fewer replies made it back. If you
add to the app, keep large buffers out of internal RAM.

## Licence

AGPL-3.0-or-later, like NoModem (see `LICENSE`). NoModem itself is in `nomodem/` with its own licences and credits.
