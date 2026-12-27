# 09_can

## What it shows

`Kvasir::Can::Bus` (chip_stm32f413 `chip/Can.hpp`): bxCAN1 on PB8 (RX) / PB9 (TX), AF8, through the
isolated ISO1050 on X5, 500 kbit/s. The bit timing is solved at compile time from PCLK1 (50 MHz):
BRP 5, TS1 16, TS2 3, sample point 85 %. Frame 0x302 (a little-endian counter, then "psu3") goes out
every 500 ms; every frame received is logged and echoed back with id + 1; once a second the counts
and the error counters (ESR) are logged. Bus-off is left by the hardware (ABOM); a failed
initialization is retried by the bus itself (below).

X5 needs 5 V on pin 4 against pin 1 (the bus side is powered only from there) and 120 ohm at each end
of the bus - the board has no termination. psu302/CLAUDE.md has the pinout.

From the host (candleLight on `can0`, 500 kbit/s), Python only:

```
python3 -c 'import socket,struct;s=socket.socket(socket.AF_CAN,socket.SOCK_RAW,socket.CAN_RAW);s.bind(("can0",));s.send(struct.pack("=IB3x8s",0x123,8,bytes(range(1,9))))'
```

## Expected log

```
09_can: 500 kbit/s, BRP 5 TS1 16 TS2 3 = sample point 850 permille, init ok
sent 1 full 0 rx 0 overruns 0 | tec 0 rec 0 lec 0 bus-off false passive false init true
rx id 0x123 dlc 8: 01 02 03 04 05 06 07 08
sent 3 full 0 rx 1 overruns 0 | tec 0 rec 0 lec 0 bus-off false passive false init false
```

`init true` in the first second is normal mode not reached yet (11 recessive bits). `full` counting
up and `tec` rising to 128 (passive) means nobody acknowledges: no other node, no 5 V on X5 pin 4,
or no termination. On the host every 0x302 shows up, and a sent 0x123 comes back as 0x124.

`init FAILED (no INAK)` in the first line: the CAN did not reach initialization mode at boot (RM0430
32.9.2: INRQ waits for the current bus activity to end - a CANRX that never goes idle, or no CAN clock;
whether an unpowered X5 does it is not known yet, the board run is owed). The bus's `Hook::MainLoop` entry
(`Can::Bus::turn()`, run by the loop's `Startup::run<Kvasir::Hook::MainLoop>()`; the bus's last template
argument is the clock it times the pauses with) tries again 1 s later, then after 2, 4, 8 ... s (at most
10 min) until it works, and the example says so once:

```
09_can: 500 kbit/s, BRP 5 TS1 16 TS2 3 = sample point 850 permille, init FAILED (no INAK)
init ok (re-initialized 1 times)
```
