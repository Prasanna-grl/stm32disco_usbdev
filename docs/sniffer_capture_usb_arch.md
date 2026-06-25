# Sniffer Capture and USB Framing Architecture

This note maps the current edge-capture and USB packet framing path in
`Core/Src/main.c` and `Core/Src/sniffer.c`. The implementation is modeled after
Google Chromium Twinkie: timer input-capture records CC edges through DMA, and
timer compare events add overflow sentinels into the same DMA stream so the host
can reconstruct timing.

## High-Level Flow

1. `main()` initializes clocks, GPIO, SYSCFG DMA remap, timers, comparators, USB,
   and the sniffer state.
2. `sniffer_start_capture()` starts circular DMA capture for CC1 and CC2.
3. DMA half-transfer and transfer-complete callbacks mark which half of each
   circular capture buffer is ready.
4. The foreground loop repeatedly calls `sniffer_task()`.
5. `sniffer_task()` splits ready DMA data into 64-byte USB packets.
6. Each USB packet has a 4-byte header followed by 60 bytes of captured samples.
7. `USB_Miru_Send_Packet()` submits the packet to the USB IN endpoint, and the
   USB transmit-complete callback frees that packet buffer for reuse.

## Main Loop Ownership

`Core/Src/main.c` owns peripheral setup and the main polling loop:

- `MX_SYSCFG_Init()` sets DMA remap bits before timer setup.
- `MX_TIM1_Init()` configures TIM1 for CC1 capture.
- `MX_TIM2_Init()` configures TIM2 for CC2 capture.
- `MX_COMP1_Init()` routes comparator output to TIM1 input capture.
- `MX_COMP2_Init()` routes comparator output to TIM2 input capture.
- `DMA1_Channel4_5_6_7_IRQHandler()` dispatches the shared DMA IRQ to the HAL
  handlers for both capture DMA channels.
- The infinite loop calls `sniffer_task()`, then sleeps with `__WFI()` when no
  DMA data is pending.

The loop is intentionally simple. Interrupts only mark capture-buffer readiness;
packet construction and USB submission happen in foreground code.

## Capture Hardware Path

The current capture path uses two independent timers and two DMA channels:

| Signal | Analog input | Comparator | Timer input | DMA channel | Capture buffer |
| --- | --- | --- | --- | --- | --- |
| CC1 | PA1 | COMP1 | TIM1 CH1 | DMA1 Channel 6 | `samples[0]` |
| CC2 | PA3 | COMP2 | TIM2 CH4 | DMA1 Channel 7 | `samples[1]` |

Both timer input-capture channels are configured for both-edge capture because
USB PD BMC decoding needs every transition.

`RX_CLOCK_DIV` is `19`, so with a 48 MHz timer clock the capture tick is intended
to be 2.4 MHz. Each timer period is `0xFF`, making captured values 8-bit timing
samples.

## Twinkie-Style Overflow Sentinel

The code intends to place two kinds of bytes into each `samples[]` stream:

- real edge captures from the input-capture CCR register;
- overflow sentinel samples generated when the timer reaches `0xFF`.

The important Twinkie idea is that the real capture event and the overflow
compare event share one DMA channel per CC line. The DMA peripheral address stays
pointed at the input-capture CCR register. When the compare event fires, DMA
still reads the capture CCR register, so it writes the previous/stale captured
value into the stream. The host can use this repeated/stale value as timing
continuity information.

In `sniffer_start_capture()`:

- `HAL_TIM_IC_Start_DMA(&htim1, TIM_CHANNEL_1, samples[0], RX_COUNT)` starts CC1
  capture DMA.
- `HAL_TIM_IC_Start_DMA(&htim2, TIM_CHANNEL_4, samples[1], RX_COUNT)` starts CC2
  capture DMA.
- `__HAL_TIM_ENABLE_DMA(&htim1, TIM_DMA_CC2)` and
  `__HAL_TIM_ENABLE_DMA(&htim2, TIM_DMA_CC2)` enable the compare/sentinel DMA
  request.
- `TIM1->CCER |= TIM_CCER_CC2E` and `TIM2->CCER |= TIM_CCER_CC2E` enable the
  compare channel used as the sentinel source.

Note: there are comments in `main.c` and `sniffer.c` describing TIM2 CC2 as the
sentinel, while `MX_TIM2_Init()` currently configures output compare on
`TIM_CHANNEL_4`. That is worth reviewing before changing the data format,
because the intended Twinkie behavior depends on the compare channel and DMA
request mapping matching the active hardware route.

## Buffer Layout

`Core/Inc/sniffer.h` defines the sizes:

```c
#define EP_BUF_SIZE 64
#define EP_PACKET_HEADER_SIZE 8
#define EP_EDGE_PAYLOAD_SIZE 56
#define EP_TAIL_ANALOG_SIZE 10
#define EP_ANALOG_PACKET_MARKER 0x20
#define RX_EDGE_CHUNKS_PER_HALF 8
#define RX_COUNT (2 * RX_EDGE_CHUNKS_PER_HALF * EP_EDGE_PAYLOAD_SIZE)
#define RX_HALF_COUNT (RX_COUNT / 2)
```

Capture buffers:

```c
static uint8_t samples[2][RX_COUNT];
```

Each channel has one 896-byte circular DMA buffer. Acquisition is still circular
DMA with half-complete and complete callbacks, but each half is now sized to map
exactly to eight host-compatible edge packets:

- 8 edge packets carrying 56 samples each, for 448 samples;
- 1 `01 20` analog/status packet after the edge packets;
- no residual edge-copy tail is generated.

Across both CC channels, `filled_dma` still uses the original 32-bit map. The
bits are now treated as four 8-bit DMA-half groups:

- bits `0..7`: CC1 first half;
- bits `8..15`: CC1 second half;
- bits `16..23`: CC2 first half;
- bits `24..31`: CC2 second half.

USB packet buffers:

```c
static uint8_t ep_buf[2][EP_BUF_SIZE];
```

There are two 64-byte USB packet buffers. `free_usb` is a bitmask where bit 0 and
bit 1 indicate whether `ep_buf[0]` and `ep_buf[1]` are free.

## DMA Readiness Bit Map

`filled_dma` is a 32-bit readiness bitmap shared between DMA callbacks and the
foreground task.

For CC1, bits `0..15` correspond to `samples[0]` sub-buffers.
For CC2, bits `16..31` correspond to `samples[1]` sub-buffers.

When a DMA half finishes, `sniffer_process_dma_buffer(channel, buffer_idx)` sets
eight bits at once:

| Channel | Half | `tstamp_idx` | `filled_dma` bits |
| --- | --- | --- | --- |
| CC1 | first half | 0 | 0..7 |
| CC1 | second half | 1 | 8..15 |
| CC2 | first half | 2 | 16..23 |
| CC2 | second half | 3 | 24..31 |

The active callbacks are:

- `HAL_TIM_IC_CaptureHalfCpltCallback()` for first-half ready;
- `HAL_TIM_IC_CaptureCallback()` for second-half ready.

If the opposite half or the same half is still marked filled when a new DMA
callback arrives, `overflow_count` is incremented and bit 15 of the sequence word
is set as an overflow flag for the host.

## Metadata Snapshots

The DMA callback records metadata per half-buffer group:

```c
static volatile uint16_t snap_seq[4];
static volatile uint16_t snap_tstamp[4];
static volatile uint32_t snap_tstamp32[4];
```

For every half-buffer completion:

- `snap_tstamp[tstamp_idx]` receives a 16-bit SysTick-derived timestamp;
- `snap_tstamp32[tstamp_idx]` receives the 32-bit timestamp used by the USB
  packet header;
- `snap_seq[tstamp_idx]` receives a sequence base word;
- `filled_dma` is updated to publish the eight ready sub-buffers.

The sequence base is built as:

```c
uint16_t sq = ((seq++ << 3) & 0x0FF8) | ((uint16_t)channel << 12);
```

Meaning:

- bits `0..2` are left clear in the base and later hold the sub-buffer index
  inside the half-buffer group;
- bits `3..11` carry the incrementing sequence number;
- bit `12` carries the channel (`0` = CC1, `1` = CC2);
- bit `15` is set when an overflow condition is detected.

The active send path in `sniffer_task()` uses `snap_seq` and `snap_tstamp32`.
There are older alternate functions in `sniffer.c` behind `#if 0`; those are not
the active runtime path.

## USB Packet Format

Every transmitted USB packet is exactly 64 bytes. Edge packets now use the
host-compatible 8-byte header and 56-byte edge payload:

| Byte range | Size | Meaning |
| --- | ---: | --- |
| `0..1` | 2 | little-endian sequence word; low 3 bits are chunk index |
| `2..5` | 4 | little-endian 32-bit timestamp |
| `6` | 1 | edge marker, currently `0x13` |
| `7` | 1 | chunk marker, currently `0x18 - chunk_index` |
| `8..63` | 56 | raw captured edge sample bytes |

After every 8 edge packets, the task sends one analog/status packet:

| Byte range | Size | Meaning |
| --- | ---: | --- |
| `0` | 1 | analog/status marker `0x01` |
| `1` | 1 | marker/value `0x20`, matching the working `01 20` packet family |
| `2..5` | 4 | little-endian 32-bit timestamp |
| `6..7` | 2 | status placeholder, currently `00 00` |
| `8..17` | 10 | analog/status placeholder, currently zero-filled |
| `18..63` | 46 | intentionally left untouched/stale, matching the working capture behavior |

## Active Sniffer Task

`sniffer_task()` is the active foreground function called by `main()`.

It keeps static cursors:

- `u`: next USB packet buffer to try;
- `active_group`: current DMA half group, or `0xff` when scanning for a new one;
- `packet_idx`: packet index inside the current 9-packet framed group.

For each ready 448-byte DMA half:

1. Scan `filled_dma` for a complete 8-bit half-buffer group.
2. Pick a free USB buffer using `free_usb`.
3. For `packet_idx 0..7`, build an edge packet and copy 56 samples.
4. For `packet_idx 8`, build the `01 20` analog/status packet by writing only
   bytes `0..17`; bytes `18..63` remain stale from the previous use of that USB
   buffer.
5. Clear the selected `free_usb` bit before submitting the packet.
6. Call `USB_Miru_Send_Packet(u)`.
7. If the send starts successfully, advance `packet_idx`.
8. After the analog/status packet is accepted, clear the 8 `filled_dma` bits for
   the completed DMA half.
8. If USB is busy, restore the `free_usb` bit and retry later.

The USB completion path is outside `sniffer.c`: `USB_DataIn_TxComplete_Callback()`
sets the transmitted buffer bit in `free_usb`, making that `ep_buf[]` slot
available for the next packet.

## Places To Change Later For Data Formatting

The main packet-format touch points are:

- header size and payload split: `EP_PACKET_HEADER_SIZE`,
  `EP_EDGE_PAYLOAD_SIZE`, `EP_ANALOG_PACKET_MARKER`, `EP_BUF_SIZE` in
  `Core/Inc/sniffer.h`;
- edge header construction: `sniffer_build_edge_header()` in
  `Core/Src/sniffer.c`;
- edge packet copy: `sniffer_prepare_edge_packet()`;
- `01 20` analog/status packet construction: `sniffer_prepare_analog_packet()`;
- group send state: `sniffer_task()`;
- metadata generated at DMA half completion: `sniffer_process_dma_buffer()`;
- USB transfer length: currently `USB_Miru_Send_Packet()` sends a fixed 64 bytes.
