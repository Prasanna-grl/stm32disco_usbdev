# Host-Side USB Header Analysis

This note analyzes the pasted host-side USB sniffer data from:

Header-only sample:

`/home/prasanna/.codex/attachments/b55d989d-a89a-45f3-a3a8-f30592696689/pasted-text.txt`

Full 64-byte packet sample:

`/home/prasanna/.codex/attachments/39321e33-bff5-46e5-bae2-f453485f2bea/pasted-text.txt`

Active-PD focused sample:

`/home/prasanna/.codex/attachments/440a5570-fed9-4f16-8413-a23c5e624df0/pasted-text.txt`

The full packet data gives a much better picture than the first header-only
sample. Field names are still hypotheses until we compare against device-side
firmware, but the byte counts and packet families are now much clearer.

## Capture Summary

The first pasted header-only data contains 552 lines and 350 packet headers.
The full packet data contains 705 complete 64-byte packets.
The active-PD focused sample contains 462 complete 64-byte packets.

Grouped by host frame:

| Frame shape | Count | Meaning |
| --- | ---: | --- |
| 8 chunks | 32 | edge-data block only |
| 9 chunks | 3 | one `01 20` record adjacent to one edge-data block |
| 1 chunk | 67 | standalone `01 20` record |

For the full packet data:

| Packet family | Count | Shape |
| --- | ---: | --- |
| edge packet | 560 | 8-byte header + 56 edge sample bytes |
| `01 20` packet | 145 | 8-byte header + 10 status/analog bytes + sample/remainder bytes |

For the active-PD focused sample:

| Packet family | Count | Shape |
| --- | ---: | --- |
| edge packet | 416 | 8-byte header + 56 edge sample bytes |
| `01 20` packet | 46 | 8-byte header + 10 status/analog bytes + sample/remainder bytes |

Grouped by header family in the header-only sample:

| Header pattern | Count | Candidate family |
| --- | ---: | --- |
| byte0 varies, byte1 is `08/09/0a/48/49/4a` | 280 | CC edge-data packet |
| `01 20 ...` | 70 | another record type, likely analog/status/mixed-data |

This strongly suggests the 64-byte USB stream carries at least two record types.

## Stronger Model From Full Packets

The full packets support this model:

```text
Edge block:
  8 packets * (8-byte header + 56 edge bytes)
  = 448 edge bytes carried from a DMA half-buffer

Tail/mixed packet:
  8-byte  header
  10-byte analog/status area
  46 visible bytes after the analog/status area
```

This lines up with the original DMA half-buffer size:

```text
RX_COUNT / 2 = 960 / 2 = 480 bytes
8 edge packets * 56 payload bytes = 448 bytes
480 - 448 = 32 bytes = 0x20
```

That makes `01 20` look less like an arbitrary two-byte type and more like:

```text
byte 0 = packet family / tail record marker candidate
byte 1 = 0x20, probably the number of valid leftover edge samples
```

The whole `01 20` packet still has 56 bytes after its 8-byte header. The first
10 bytes after the header behave like analog/status data, leaving 46 visible
bytes. The `0x20` byte may still describe a 32-byte logical remainder, but the
working USB packets do not leave bytes 50..63 blank. Later analysis of
`docs/chunk64.txt` shows those 46 bytes often match stale bytes from a previous
edge packet in the same USB double-buffer slot.

Example from frame 59:

```text
01 20 2a b2 fa 0d 03 00
00 00 01 00 00 00 01 00 ff ff
78 78 ... 78 d3 d3 ... d3
```

Split as:

```text
bytes 0..7    = 01 20 header with timestamp/status
bytes 8..17   = 10-byte status/analog area
bytes 18..63  = stale/leftover edge-looking bytes from the USB buffer
```

This also explains why the `01 20` records often contain edge-like repeated
values such as `78`, `d3`, `d2`, `05`, etc. They are not purely analog packets;
they are mixed tail packets carrying status/analog plus bytes that look like a
leftover USB-buffer payload.

## Tail Packet Stale-Buffer Behavior

`docs/chunk64.txt` gives a clearer view of the `01 20` tail packet than the
header-only data. In the active PD area, frame 114703 carries edge chunks
`d0..d7`, then frame 114841 carries a `01 20` tail:

```text
Frame 114703 Chunk 006:
d6 05 15 e6 95 0e 13 12
07 0f 13 17 1f 23 27 2f 33 37
3f 43 47 4f 53 57 5f 63 67 6f 73 77 7f 83 87 8f ...

Frame 114841:
01 20 de 01 96 0e 75 13
00 00 59 06 ff ff 4c 14 ff ff
3f 43 47 4f 53 57 5f 63 67 6f 73 77 7f 83 87 8f ...
```

The 46 bytes after the tail analog/status area match chunk `d6` starting at
payload offset 10, not the last 32 DMA samples. This is exactly what would
happen if the firmware writes only bytes 0..17 of the tail packet and then
sends the whole 64-byte USB buffer without clearing bytes 18..63. With two USB
buffers and alternating sends:

```text
buffer A: d0
buffer B: d1
buffer A: d2
buffer B: d3
buffer A: d4
buffer B: d5
buffer A: d6
buffer B: d7
buffer A: 01 20 tail header + analog, bytes 18..63 still from d6
```

So the post-analog tail bytes should be treated as stale USB-buffer content in
the working capture, not necessarily as intentional packet data. This matters
for firmware compatibility because zeroing the tail packet or deliberately
copying only 32 residual DMA bytes changes what the host sees.

## Candidate 8-Byte Header Format

All observed packets use 8 header bytes:

```text
byte 0    byte 1    byte 2..5           byte 6..7
seq/sub   type/ch   timestamp, LE u32   record-specific trailer
```

Compared with the current firmware in `sniffer.c`, this looks like:

- current firmware: 4-byte header + 60-byte payload;
- observed edge packets: 8-byte header + 56-byte edge payload;
- observed `01 20` packets: 8-byte header + 10-byte status/analog area +
  candidate 32-byte leftover sample area + 14 uncertain bytes.

The observed 32-bit timestamp is a major difference from the current 16-bit
timestamp in `sniffer_task()`.

## Edge-Data Header Pattern

Example edge block:

```text
Chunk 000 Header: 30 48 7a f1 f9 0d 13 18
Chunk 001 Header: 31 48 7a f1 f9 0d 13 17
Chunk 002 Header: 32 48 7a f1 f9 0d 13 16
...
Chunk 007 Header: 37 48 7a f1 f9 0d 13 11
```

Observed behavior:

- edge records appear in groups of 8 chunks;
- byte 0 increments by 1 inside a group;
- byte 0 low nibble is the chunk index `0..7`;
- byte 0 high nibble increments by `0x10` for each next edge block and wraps at
  `0xf0 -> 0x00`;
- byte 1 is usually one of `08`, `09`, `0a`, `48`, `49`, `4a`;
- byte 1 bit `0x40` appears to distinguish the second CC channel or direction;
- byte 1 low nibble increments slowly with sequence wrap: `8`, then `9`, then
  `a`;
- bytes 2..5 are constant across all 8 chunks in a block;
- bytes 2..5 decode cleanly as a little-endian 32-bit timestamp;
- byte 6 is always `13` in the edge-data packets;
- byte 7 often descends from `18` to `11` across chunks 0..7 in simple blocks.

Candidate edge header:

```text
byte 0:
  bits 0..2  = chunk index within the 8-packet edge block
  bits 4..7  = edge block sequence low nibble

byte 1:
  bit 6      = channel selector candidate, 0 for one CC line, 1 for the other
  bits 0..3  = sequence/page/type value candidate
  bit 3      = set in observed edge-data packets

byte 2..5:
  little-endian 32-bit timestamp for the whole 8-packet edge block

byte 6:
  constant 0x13, likely edge record marker, format marker, or length/status

byte 7:
  marker/count field candidate; often 0x18 - chunk_index, but active PD traffic
  shows other values
```

The first two bytes may also be intended as one little-endian 16-bit word. If so,
the sequence/channel information is packed into values such as `0x4830`,
`0x0840`, `0x4850`, etc. The byte-level view is easier to reason about from the
observed progression.

## Edge Timestamp Pattern

The edge timestamps alternate between two recurring gaps:

```text
CC? block -> other CC? block: about 0x966a to 0x96d7 ticks
paired block -> next paired block: about 0x2367 to 0x23d6 ticks
```

Examples:

```text
30/48 ts 0df9f17a -> 40/08 ts 0dfa87e4: dt 0x966a
40/08 ts 0dfa87e4 -> 50/48 ts 0dfaab4f: dt 0x236b
50/48 ts 0dfaab4f -> 60/08 ts 0dfb4224: dt 0x96d5
60/08 ts 0dfb4224 -> 70/48 ts 0dfb65fa: dt 0x23d6
```

That alternating rhythm supports the idea that byte 1 bit `0x40` is separating
two related streams, likely CC1 and CC2 edge streams. The smaller delta may be
the second channel following the first; the larger delta may be the wait until
the next period/event.

## Active PD Observations

The active-PD focused sample keeps the same 64-byte packet size and the same two
main packet families, but it changes several details that matter for a faithful
emulation.

Frame shapes in the active sample:

| Frame shape | Count |
| --- | ---: |
| 1 chunk | 41 |
| 8 chunks | 41 |
| 9 chunks | 5 |
| 16 chunks | 3 |

The 16-chunk frames look like two edge blocks coalesced into one host frame,
not a different packet size. For example, frame 25235 contains one edge block
starting at `f0 0e ...`, then another starting at `00 0f ...`.

The active edge packet `byte 1` values are wider than the first short sample:

```text
00, 01, 02, 0e, 0f, 40, 41, 4e, 4f
```

This reinforces the idea that byte 1 contains channel plus sequence/page
metadata, not only a fixed channel id.

Active PD also shows edge packet byte 7 values beyond the simple `18..11`
countdown:

```text
13 21, 13 22, 13 23, 13 24, 13 25
```

These appear inside active edge blocks, for example frame 25235 has chunk
headers ending in `13 25`, `13 24`, `13 23`, `13 22`, `13 21` before the next
edge block begins. So byte 7 should be treated as a record marker/count field,
not hard-coded as only `0x18 - chunk_index`.

## `01 20` Header Pattern

Example standalone records:

```text
Frame 59  Header: 01 20 2a b2 fa 0d 03 00
Frame 139 Header: 01 20 14 df fa 0d 03 00
Frame 613 Header: 01 20 66 c1 fb 0d 00 00
Frame 399 Header: 01 20 8b 66 fb 0d 06 00
```

Observed behavior:

- byte 0 is always `01`;
- byte 1 is always `20`;
- bytes 2..5 decode as a little-endian 32-bit timestamp;
- in the first/header-only sample, bytes 6..7 are one of `00 00`, `03 00`, or
  `06 00`;
- counts for byte 6..7 in that first/header-only sample:
  - `00 00`: 28 packets;
  - `03 00`: 34 packets;
  - `06 00`: 8 packets.

Candidate interpretation:

```text
byte 0:
  tail/mixed packet marker candidate

byte 1:
  0x20, likely 32 valid leftover CC edge samples from the DMA half-buffer

byte 2..5:
  little-endian 32-bit timestamp

byte 6..7:
  little-endian status/flags field

byte 8..17:
  10-byte analog/status area, likely five little-endian 16-bit fields

byte 18..49:
  32-byte candidate leftover CC edge sample area

byte 50..63:
  uncertain 14-byte area
```

The values `0x0000`, `0x0003`, and `0x0006` look like a small bitfield rather
than a counter. This may be related to analog/status data, CC line state, or a
mixed packet type. Full-packet examples show the payload split more clearly, but
the exact meaning of this field still cannot be proven yet.

In the active-PD focused sample, bytes 6..7 are different: all observed `01 20`
packets use `xx 13`.

Observed active-PD `01 20` byte 6..7 values:

```text
4f 13, 52 13, 56 13, 59 13, 5c 13, 5f 13, 62 13, 65 13,
68 13, 6b 13, 6f 13, 72 13, 75 13, 78 13, 7b 13, 7e 13
```

The most frequent active values in this sample are:

```text
56 13: 8 packets
72 13: 5 packets
6f 13: 4 packets
6b 13: 4 packets
```

This makes the field look more like a status/count/event marker than a simple
flag field. It may encode where active PD edge data starts or ends, how much
useful edge data exists in the tail packet, or a parser state associated with
PD packet activity.

In the full packet data, the 10-byte area after the header repeatedly appears as
five little-endian 16-bit fields. Examples:

```text
00 00 60 0c ff ff 5f 0c ff ff
00 00 01 00 00 00 01 00 ff ff
ff ff 5f 0c ff ff 5e 0c ff ff
```

Values like `0x0c60`, `0x0c5f`, small integers, `0x0000`, and `0xffff` make this
look like sampled analog/status metadata rather than edge-byte data.

In the active-PD focused sample, the same five-field shape remains, but values
often cluster around `0x0656`, `0x0657`, and `0x144d..0x1450`:

```text
00 00 57 06 ff ff 4d 14 ff ff
00 00 56 06 ff ff 4e 14 ff ff
ff ff 57 06 ff ff 50 14 ff ff
```

That strengthens the analog/status interpretation: these do not look like edge
timestamps, but they do look like sampled ADC/state words.

## Mixed Analog/Edge Possibility

You mentioned another packet type that may carry:

- 8 bytes of header;
- 10 bytes of analog data;
- 32 bytes of CC edges.

The full packet data strongly supports that the `01 20` family is this
mixed/status/tail packet family:

- it is not part of the 8-chunk edge block sequence;
- it has a different fixed type word;
- its trailer bytes behave like flags/status, not chunk countdown;
- it frequently appears between edge blocks.

If the valid mixed payload is 10 analog/status bytes + 32 edge bytes, that
accounts for 42 of the 56 post-header bytes, leaving 14 bytes for padding,
stale buffer contents, counters, reserved fields, or an additional mode-specific
field. Because the USB transfer is always 64 bytes, those last 14 bytes may
still contain old values if the device does not clear the packet buffer.

Additional full-packet examples with apparent PD activity show `01 20` packets
whose header bytes 6..7 can appear as values like `68 13`, `6f 13`, or `7b 13`
instead of only `00 00`, `03 00`, and `06 00`. That suggests bytes 6..7 are not
fully understood yet; they may encode state, sample count, event count, or a
PD-specific marker in active traffic.

The focused active sample confirms this is not a rare one-off: `xx 13` is the
normal `01 20` form during active PD data in that capture.

## Active PD Decode Proof

The active-PD edge samples can be decoded into real USB-PD packets.

The decode path that worked:

1. Use the active CC stream. In the focused sample this is the edge-packet stream
   where header byte 1 does not have bit `0x40` set.
2. Append the candidate 32 residual edge bytes from each `01 20` tail packet
   (`bytes 18..49`) into the same stream.
3. Drop consecutive duplicate samples. These behave like stale/overflow marker
   samples, and they otherwise create zero deltas.
4. Compute byte-to-byte deltas modulo 256.
5. Treat deltas `3/4/5` as half-bit intervals and `7/8/9` as full-bit intervals.
6. Decode BMC as:
   - full interval (`~8`) = data `0`;
   - two half intervals (`~4 + ~4`) = data `1`.
7. Group decoded bits into 5-bit symbols, LSB-first.
8. Search for USB-PD ordered-set symbols:
   - `SYNC1 = 0x18`;
   - `SYNC2 = 0x11`;
   - `EOP = 0x0d`;
   - SOP = `SYNC1 SYNC1 SYNC1 SYNC2`.
9. Decode 4b5b data symbols into nibbles, pair low nibble first into bytes.
10. Verify the final 4 bytes as CRC-32 over the preceding PD message bytes.

This produced CRC-valid USB-PD packets, so the edge data is not just visually
PD-like; it is sufficient to reconstruct packet bytes.

Examples decoded from the active-PD focused sample:

| Run | Packet | Header | Decoded bytes |
| ---: | --- | --- | --- |
| 0 | Source_Capabilities | `0x41a1`, rev 2, id 0, 4 PDOs | `a1 41 2c 91 11 0a 2c d1 12 00 2c b1 14 00 45 41 16 00 47 57 42 e2` |
| 1 | GoodCRC | `0x0041`, id 0 | `41 00 bb 6c bb a8` |
| 2 | Request | `0x1082`, rev 2, id 0, 1 data object | `82 10 00 00 80 13 67 5a 67 3d` |
| 4 | Accept | `0x03a3`, rev 2, id 1 | `a3 03 6f ac fa 5d` |
| 7 | PS_RDY | `0x05a6`, rev 2, id 2 | `a6 05 1f fd ee c9` |
| 14 | DR_Swap | `0x0489`, rev 2, id 2 | `89 04 e4 f5 f5 ac` |
| 24 | VCONN_Swap | `0x08ab`, rev 2, id 4 | `ab 08 ef ff f1 02` |
| 26 | Not_Supported | `0x0d90`, rev 2, id 6 | `90 0d 58 e4 29 4e` |
| 38 | Reject | `0x0aa4`, rev 2, id 5 | `a4 0a 0c 82 67 6b` |

The decoded Source Capabilities PDOs are:

```text
PDO1: Fixed 5.00 V, 3.00 A, raw 0x0a11912c
PDO2: Fixed 9.00 V, 3.00 A, raw 0x0012d12c
PDO3: Fixed 15.00 V, 3.00 A, raw 0x0014b12c
PDO4: Fixed 20.00 V, 3.25 A, raw 0x00164145
```

The active stream also contains CRC-valid Vendor Defined Messages, for example:

```text
af 17 02 a0 00 ff 6c 33 3b d5
8f 32 42 a0 00 ff 3c 41 01 ff 00 00 00 00 0d c9 35 36
af 1c 02 a0 00 ff 7d 02 eb a2
```

These decoded packets confirm the key framing rule for firmware work: the
receiver must be able to reconstruct one continuous edge stream from the 8 edge
packets plus the `01 20` residual bytes, while ignoring duplicate stale samples.

## Relationship To Current Firmware

Current active firmware framing in `Core/Src/sniffer.c`:

```text
byte 0..1  sequence word, little-endian
byte 2..3  timestamp word, little-endian
byte 4..63 60 bytes of raw captured samples
```

Observed host-side framing:

```text
edge packet:
  byte 0..1   sequence / channel / stream word candidate
  byte 2..5   timestamp, little-endian u32
  byte 6..7   edge record marker / reverse chunk marker
  byte 8..63  56 edge sample bytes

tail/mixed `01 20` packet:
  byte 0      tail/mixed marker candidate
  byte 1      0x20, likely 32 valid leftover edge sample bytes
  byte 2..5   timestamp, little-endian u32
  byte 6..7   status/flags/count field candidate
  byte 8..17  10 analog/status bytes
  byte 18..49 32 candidate leftover edge sample bytes
  byte 50..63 uncertain/stale/padding/mode-specific bytes
```

The current firmware compatibility direction is:

- `EP_PACKET_HEADER_SIZE` changed from `4` to `8`;
- `EP_PAYLOAD_SIZE` changed from `60` to `56`;
- a 32-bit timestamp source or synthesized 32-bit timestamp;
- new edge-record header construction;
- `RX_COUNT` adjusted to 896 bytes so each DMA half is exactly 448 bytes and
  maps to eight 56-byte edge payloads;
- one `01 20` analog/status packet sent after each 8-packet edge group;
- the `01 20` packet writes only bytes 0..17, leaving bytes 18..63 stale to
  match the working USB double-buffer behavior;
- USB transmit length can remain 64 bytes.

## Working Hypotheses

Strong:

- The observed format uses 64-byte USB packets with 8-byte headers.
- Edge data is sent in groups of 8 chunks.
- Edge chunk payload size is 56 bytes in the full packet data.
- Edge bytes 2..5 are a little-endian 32-bit timestamp shared by the 8 chunks.
- Edge byte 0 contains chunk index and sequence information.
- The `01 20` packets are a mixed tail/status family, not pure edge packets and
  not pure analog packets.
- `0x20` in `01 20` likely means 32 valid leftover edge samples, matching
  `480 - (8 * 56)`.
- Active PD edge samples decode into CRC-valid USB-PD packets when duplicate
  stale samples are ignored and `01 20` residual bytes are included.

Likely:

- Edge byte 1 bit `0x40` identifies the second CC stream.
- Edge byte 7 is a marker/count field; in simple blocks it behaves like a
  reverse chunk counter, but active PD can use other values.
- `01 20` bytes 8..17 are five little-endian analog/status fields.
- `01 20` bytes 18..63 are often stale USB-buffer bytes. Frame 114841 in
  `docs/chunk64.txt` matches frame 114703 chunk `d6` at payload offset 10,
  which fits a two-buffer sender that writes only the first 18 bytes of the
  analog/status packet.
- `01 20` bytes 6..7 are flags/status/count/event metadata; idle/status samples
  can look like `00/03/06 00`, while active PD uses `xx 13`.

Unknown:

- Exact semantic meaning of edge byte 6 constant `0x13`.
- Whether byte 1 low nibble is pure sequence extension, type, timer id, or
  channel/page metadata.
- Exact meaning of the five 16-bit fields in the `01 20` analog/status area.
- Exact meaning of `01 20` bytes 6..7, especially when they appear as `xx 13`
  in active PD traffic examples.
- Exact host impact of `01 20` bytes 18..63 beyond matching the working stale
  double-buffer behavior.
- Whether there are additional packet families not present in this pasted
  header-only sample.

## Data Needed To Confirm

The next most useful confirmation would be targeted full 64-byte packet groups:

- one full 8-chunk edge block;
- its immediately following `01 20` packet;
- one full active-PD block where the `01 20` header has `xx 13` in bytes 6..7;
- known CC/analog physical state while capturing, if possible;
- host frame numbers or timestamps preserved if available.

With that, we can verify which part of the `01 20` packet is valid residual edge
data, whether the last 14 bytes are stale/padding, and how bytes 6..7 change
during real PD packet activity.
