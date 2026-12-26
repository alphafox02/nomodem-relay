# Wired UDP over the S31 UMTS lab link

This image connects the Function CoreBoard Ethernet port to the NoModem 3G
demonstration. The default build uses USB for timing and control. An experimental
build lets the S31 recover timing and start access on its first Ethernet packet.
Sensor data travels through Ethernet in both modes.

The demo uses a fixed, modified OpenBTS-UMTS Band VII cell, a **public,
disposable lab profile** and a single UDP endpoint on the isolated lab link.
Use a shielded, attenuated setup. Keep the sensor cable on a private network.
Both modes default to one session per boot. The firmware handles one
outstanding request at a time, up to eight per session, then attempts
channel release. The Ethernet trigger can optionally accept later sessions.
There is no general IP routing or automatic retry after a failed session.

## Build

From the repository root, with ESP-IDF master and the S31 toolchain installed, run

    git submodule update --init
    sh umts/test.sh
    . ~/esp/esp-idf-master/export.sh
    cd umts
    idf.py --preview -DIDF_TARGET=esp32s31 build

The host test uses two real loopback sockets, malformed lengths, every valid
request size and the idle timeout. It needs a C compiler and no radio.

By default the board provides DHCP on 192.168.77.1/24 and listens on UDP 5000.
For a directly connected PC with a fixed address, open **Wired UMTS lab** in
`idf.py menuconfig`, select **Disable DHCP server on the wired side** and set
a distinct board address in the PC's /24. Rebuild. Check the partition layout
and back up any existing firmware before flashing this project on the S31.

### Optional Ethernet trigger

In `idf.py --preview menuconfig`, open **Wired UMTS lab**, select **Start a
conducted lab session on the first Ethernet datagram**, save and rebuild.
Check for `CONFIG_UMTS_WIRED_AUTONOMOUS=y` in sdkconfig. Keep this option off
for the original USB test. The LTE project uses its own build configuration.

**Any nonempty datagram up to 52 bytes from the local /24 can trigger RF access
in this mode.** Connect only a trusted sensor on the isolated cable. The board
waits for link, saves the first request and its sender, then checks the pilot,
frame number, MIB, segmented SIB5 and local clock before starting access.
It stops on acquisition failure. The [receiver notes](../nomodem/components/common/umts_acquire/README.md)
describe the fixed lab parameters and checks.

### More than one session per boot

With the Ethernet trigger enabled, select **Accept another Ethernet session
after clean release** (`CONFIG_UMTS_WIRED_REARM=y`). After eight responses or
a two-second idle period the S31 requests release. Once it has checked the
release command, sent Release Complete and closed the cellular socket and
interface, it clears the previous access state. The Ethernet socket stays
open. A datagram that arrives during release can start the next session.
The board performs a fresh cell search and attach for each session.

Keep the application to one outstanding request. UDP buffers are finite.
Allow time for release and reattachment before timing out. The board stops on
a failed session or release. Before rebooting in that case, confirm the cell
has cleared the old channel. No data is replayed automatically across attaches.

## Conducted test

1. Start the matching isolated cell and test subscriber. Check the dedicated
   channel is idle. See the [host notes](../nomodem/apps/umts_prach/host/README.md).
   In the existing `s31-echo` namespace run the fixture from the relay root.

       sudo ip netns exec s31-echo python3 -I -u nomodem/apps/umts_prach/host/fixtures/ue_relay_lab.py

   Alternatively, an Ethernet-triggered build with **Use the lab host tunnel
   responder** (`CONFIG_UMTS_WIRED_TUNNEL_PEER=y`) selects 192.0.2.1.
   Run this command on the Linux host with the existing 192.0.2.1 address
   and the lab UE pool routed via `sgsntun`. It binds only to that device.
   Use the responder matching your image.

       python3 -I -u nomodem/apps/umts_prach/host/fixtures/ue_relay_lab.py --host-tunnel

2. For the **Ethernet trigger**, skip the USB tools. Wait for the Ethernet link
   and the board IP to come up, then go to step 3. An optional serial observer
   can check for `AUTO_READY`. For the **default build**, wait to send sensor
   traffic until the PC prints `WIRED_READY`.

   For the default build only, install NumPy, SciPy and PySerial. Set `PORT` to USB-JTAG
   and `UART` to the independent UART0 adapter on the **same S31**. From
   the relay root run the following commands. The final command transmits.
   Use a fresh recording directory outside the checkout.

       cd nomodem/apps/umts_prach/host
       sh build-beacon.sh
       python3 -B trace.py /tmp/wired-run-01 build/beacon --one-wired-conducted-test

3. Run the sensor from the relay root on the Ethernet PC.
   Use `--board ADDRESS` and `--port PORT` if you changed the defaults.

       python3 umts/sensor.py

The sensor queues its first request during cell acquisition. Once the bearer
opens, two seconds of idle time ends the session. Valid requests contain 1–52
bytes. The fixture on UDP port 39031 returns `OK:` and the reversed
payload. The relay accepts replies up to 128 bytes.

Look for eight verified sensor responses and eight matching fixture exchanges.
For the Ethernet trigger, the optional serial log should show `AUTO_VERIFIED`,
`RELAY_DONE matched=8 result=0`, `RRC_RELEASE verified=1` and `RRC_RELEASE result=0`.
The USB test reports `WIRED_FORWARDED count=8 released=1`.
Confirm the cell received Release Complete
and stopped dedicated-channel processing. A successful local send alone cannot
establish delivery. Keep raw traces private.

## Test repeated sessions

With both the Ethernet trigger and rearming enabled, run the following
instead of the default eight-packet sensor. Supply the board's private
address if it differs from the default.

    python3 umts/sensor.py --check-rearm

The sensor sends eight packets, then immediately sends a ninth from a
second socket during the first release. It waits eight seconds after that
reply and sends two final packets from the original socket. Check for 11
verified replies, three separate attaches and three Release Complete
messages on the cell. A passive serial log can confirm three `AUTO_REARM`
events, with no intervening reboot. The three sessions should carry eight,
one and two requests respectively.
