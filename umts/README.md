# Wired UDP over the S31 UMTS lab link

This image connects the Function CoreBoard Ethernet port to the host-assisted
NoModem 3G demonstration. USB supplies timing and control. Sensor payloads
enter and leave the board through its Ethernet port.

The demo uses a fixed, modified OpenBTS-UMTS Band VII cell, a **public,
disposable lab profile** and a single UDP endpoint in an isolated namespace.
Use a shielded, attenuated setup. Keep the sensor cable on a private network.
The host explicitly starts one access procedure per boot. The firmware handles
one outstanding request at a time, up to eight per session, then attempts
channel release. It does not provide general IP routing or automatic reconnect.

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

## Conducted test

1. Start the matching isolated cell and test subscriber. Check the dedicated
   channel is idle. See the [host notes](../nomodem/apps/umts_prach/host/README.md).
   In the existing `s31-echo` namespace run the fixture from the relay root.

       sudo ip netns exec s31-echo python3 -I -u nomodem/apps/umts_prach/host/fixtures/ue_relay_lab.py

2. On the USB host install NumPy, SciPy and PySerial. Set `PORT` to USB-JTAG
   and `UART` to the independent UART0 adapter on the **same S31**. From
   the relay root run the following commands. The final command transmits.
   Use a fresh recording directory outside the checkout.

       cd nomodem/apps/umts_prach/host
       sh build-beacon.sh
       python3 -B trace.py /tmp/wired-run-01 build/beacon --one-wired-conducted-test

3. At `WIRED_READY`, run the sensor from the relay root on the Ethernet PC.
   Use `--board ADDRESS` and `--port PORT` if you changed the defaults.

       python3 umts/sensor.py

The sensor queues its first request during cell acquisition. Once the bearer
opens, two seconds of idle time ends the session. Valid requests contain 1–52
bytes. The fixture at 192.0.2.2 port 39031 returns `OK:` and the reversed
payload. The relay accepts replies up to 128 bytes.

Look for eight verified sensor responses, eight matching fixture exchanges and
`WIRED_FORWARDED count=8 released=1`. Confirm the cell received Release Complete
and stopped dedicated-channel processing. A successful local send alone cannot
establish delivery. Keep raw traces private.
