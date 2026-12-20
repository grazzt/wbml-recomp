# Trace format (stub)

Versioned binary format for MAME-oracle traces (PROMPT §6). To be written when the `wbtrace`
plugin lands (M0). Planned header: magic `WBMT`, u16 version, game set name, producer string,
trigger description; then typed length-prefixed records (unknown types skipped).

Record kinds planned: BUS_EVENT (cpu, type R/W, addr, data, mask), SAMPLE (epoch, frame,
RAM hashes, full register file per CPU), BANK_SWITCH, SOUND_LATCH, CHIP_WRITE, IO_WRITE,
IRQ_DELIVERY, INDIRECT_TARGET.
