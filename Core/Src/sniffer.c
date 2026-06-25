/*
 * Sniffer Module Implementation
 * USB PD Sniffer for CC1 and CC2 capture
 * STM32F072B — same silicon as Twinkie
 */

#include "sniffer.h"
#include "main.h"
#include "usb_device_app.h"
#include <string.h>

/* ── Capture buffers ── */
/* DMA writes CCRx values here in circular mode */
static uint8_t samples[2][RX_COUNT];

/* ── State shared between ISR and main loop — must be volatile ── */
static volatile uint32_t filled_dma = 0;
static volatile uint32_t free_usb = 3;
static volatile uint32_t seq = 0;
static volatile uint32_t overflow_count = 0;

/* ── Metadata arrays — written in ISR, read in main loop ── */
static volatile uint16_t sample_tstamp[4];
static volatile uint32_t sample_tstamp32[4];
static volatile uint16_t sample_seq[4];
/* Add to sniffer.c globals: */
static volatile uint16_t snap_seq[4];    /* frozen copy of sample_seq    */
static volatile uint16_t snap_tstamp[4]; /* frozen copy of sample_tstamp */
static volatile uint32_t snap_tstamp32[4];

/* Add to sniffer.c — per-group snapshot, written once in ISR, read 8× in main
 * loop */
typedef struct {
  uint16_t seq_base; /* sample_seq value at time of DMA callback */
  uint16_t tstamp;   /* timestamp at time of DMA callback        */
  uint8_t valid;     /* 1 = snapshot is valid and pending send   */
} dma_group_snapshot_t;

/* 4 groups: CC1-first, CC1-second, CC2-first, CC2-second */
static volatile dma_group_snapshot_t group_snap[4];

/* ── USB double buffer ── */
static uint8_t ep_buf[2][EP_BUF_SIZE];

typedef struct {
  uint8_t channel;
  uint8_t half;
  uint8_t tstamp_idx;
  uint16_t sample_off;
  uint32_t mask;
} sniffer_dma_group_t;

static const uint8_t analog_placeholder[EP_TAIL_ANALOG_SIZE] = {0};

/* ── Cortex-M0 atomic helper (no LDREX/STREX on M0) ── */
static inline void atomic_clear_bit_u32(volatile uint32_t *reg, uint8_t bit) {
  uint32_t primask = __get_PRIMASK();
  __disable_irq();
  *reg &= ~(1u << bit);
  __set_PRIMASK(primask);
}

static inline void atomic_clear_mask_u32(volatile uint32_t *reg,
                                         uint32_t mask) {
  uint32_t primask = __get_PRIMASK();
  __disable_irq();
  *reg &= ~mask;
  __set_PRIMASK(primask);
}

/* ─────────────────────────────────────────────────────────────────────────
 * Timestamp
 * Use SysTick — descending counter, (LOAD - VAL) gives elapsed ticks
 * ───────────────────────────────────────────────────────────────────────── */
static inline uint16_t get_timestamp(void) {
  return (uint16_t)(SysTick->LOAD - SysTick->VAL);
}

static inline uint32_t get_timestamp32(void) {
  return ((uint32_t)HAL_GetTick() << 16) | get_timestamp();
}

static inline void put_le32(uint8_t *dst, uint32_t value) {
  dst[0] = (uint8_t)(value & 0xFF);
  dst[1] = (uint8_t)((value >> 8) & 0xFF);
  dst[2] = (uint8_t)((value >> 16) & 0xFF);
  dst[3] = (uint8_t)((value >> 24) & 0xFF);
}

static sniffer_dma_group_t sniffer_get_group(uint8_t group_idx) {
  sniffer_dma_group_t group;

  group.channel = group_idx >> 1;
  group.half = group_idx & 1;
  group.tstamp_idx = (group.channel * 2) + group.half;
  group.sample_off = group.half ? RX_HALF_COUNT : 0;
  group.mask = group.half ? ((uint32_t)0xFF00 << (group.channel * 16))
                          : ((uint32_t)0x00FF << (group.channel * 16));

  return group;
}

static void sniffer_build_edge_header(uint8_t *packet,
                                      uint16_t seq_base,
                                      uint32_t timestamp,
                                      uint8_t chunk_idx) {
  uint16_t seq_word = seq_base | (chunk_idx & 0x07);

  packet[0] = (uint8_t)(seq_word & 0xFF);
  packet[1] = (uint8_t)(seq_word >> 8);
  put_le32(&packet[2], timestamp);
  packet[6] = 0x13;
  packet[7] = (uint8_t)(0x18 - chunk_idx);
}

static void sniffer_prepare_edge_packet(uint8_t usb_buf_idx,
                                        const sniffer_dma_group_t *group,
                                        uint16_t seq_base,
                                        uint32_t timestamp,
                                        uint8_t chunk_idx) {
  uint16_t off = group->sample_off + (chunk_idx * EP_EDGE_PAYLOAD_SIZE);
  uint8_t *packet = ep_buf[usb_buf_idx];

  sniffer_build_edge_header(packet, seq_base, timestamp, chunk_idx);
  memcpy(&packet[EP_PACKET_HEADER_SIZE], &samples[group->channel][off],
         EP_EDGE_PAYLOAD_SIZE);
}

static void sniffer_prepare_analog_packet(uint8_t usb_buf_idx,
                                          uint32_t timestamp) {
  uint8_t *packet = ep_buf[usb_buf_idx];

  packet[0] = 0x01;
  packet[1] = EP_ANALOG_PACKET_MARKER;
  put_le32(&packet[2], timestamp);
  packet[6] = 0x00;
  packet[7] = 0x00;

  memcpy(&packet[8], analog_placeholder, EP_TAIL_ANALOG_SIZE);
}

static uint8_t sniffer_acquire_usb_buffer(uint8_t *usb_buf_idx) {
  uint8_t u = *usb_buf_idx;

  if (!(free_usb & (1u << u)))
    u = !u;
  if (!(free_usb & (1u << u)))
    return 1;

  *usb_buf_idx = u;
  return 0;
}

static uint8_t sniffer_submit_usb_buffer(uint8_t usb_buf_idx,
                                         uint8_t *next_usb_buf_idx) {
  atomic_clear_bit_u32(&free_usb, usb_buf_idx);

  if (USB_Miru_Send_Packet(usb_buf_idx) == 0) {
    *next_usb_buf_idx = !usb_buf_idx;
    return 0;
  }

  free_usb |= (1u << usb_buf_idx);
  return 1;
}

/* ─────────────────────────────────────────────────────────────────────────
 * sniffer_process_dma_buffer
 * Called from ISR — matches Twinkie's tim_rx1_handler / tim_rx2_handler
 * channel    : 0 = CC1, 1 = CC2
 * buffer_idx : 0 = first half (DMA HTIF), 1 = second half (DMA TCIF)
 * ───────────────────────────────────────────────────────────────────────── */
#if 0
void sniffer_process_dma_buffer(uint8_t channel, uint8_t buffer_idx) {
  uint8_t tstamp_idx;
  uint32_t mask, next;
  uint32_t base_bit = channel * 16;

  if (buffer_idx == 0) {
    tstamp_idx = channel * 2;
    mask = (uint32_t)0x00FF << base_bit;
    next = (uint32_t)0x0100 << base_bit;
  } else {
    tstamp_idx = (channel * 2) + 1;
    mask = (uint32_t)0xFF00 << base_bit;
    next = (uint32_t)0x0001 << base_bit;
  }

  uint16_t ts = get_timestamp();
  uint16_t sq =
      0x0800 | ((seq++ << 4) & 0x07F0) | ((uint16_t)channel << 14);

  if (filled_dma & next) {
    overflow_count++;
    sq |= 0x8000;
  }

  /* ── Snapshot frozen here — ISR will not touch this again
   *    until next DMA half fires (by which time group is already sent) ── */
  group_snap[tstamp_idx].seq_base = sq;
  group_snap[tstamp_idx].tstamp = ts;
  group_snap[tstamp_idx].valid = 1;

  /* Legacy arrays still updated for compatibility */
  sample_tstamp[tstamp_idx] = ts;
  sample_seq[tstamp_idx] = sq;

  filled_dma |= mask;
}
#endif
void sniffer_process_dma_buffer(uint8_t channel, uint8_t buffer_idx) {
  uint8_t tstamp_idx;
  uint32_t mask;
  uint32_t next;
  uint32_t base_bit = channel * 16;

  if (buffer_idx == 0) {
    tstamp_idx = channel * 2;            /* 0 for CC1, 2 for CC2 */
    mask = (uint32_t)0x00FF << base_bit; /* first 8 sub-buffers  */
    next = (uint32_t)0x0100 << base_bit; /* check second half    */
  } else {
    tstamp_idx = (channel * 2) + 1;      /* 1 for CC1, 3 for CC2 */
    mask = (uint32_t)0xFF00 << base_bit; /* second 8 sub-buffers */
    next = (uint32_t)0x0001 << base_bit; /* check first half     */
  }

  uint16_t ts = get_timestamp();
  uint32_t ts32 = get_timestamp32();
  uint16_t sq =
      0x0800 | ((seq++ << 4) & 0x07F0) | ((uint16_t)channel << 14);

  if (filled_dma & next) {
    overflow_count++;
    sq |= 0x8000; /* overflow flag for host */
  }

  if (filled_dma & mask) {
    overflow_count++;
    sq |= 0x8000;
  }

  /* Snap: always safe to update here — __WFI ensures main loop
   * drains previous group before this fires again in normal operation */
  snap_seq[tstamp_idx] = sq;
  snap_tstamp[tstamp_idx] = ts;
  snap_tstamp32[tstamp_idx] = ts32;

  sample_seq[tstamp_idx] = sq;
  sample_tstamp[tstamp_idx] = ts;
  sample_tstamp32[tstamp_idx] = ts32;

  filled_dma |= mask;
}

/* ─────────────────────────────────────────────────────────────────────────
 * sniffer_prepare_usb_packet
 * ───────────────────────────────────────────────────────────────────────── */
#if 0
void sniffer_prepare_usb_packet(uint8_t usb_buf_idx, uint8_t dma_buf_idx) {
  uint8_t channel, sub_buf_idx, tstamp_idx;
  uint16_t off, seq_word;

  if (usb_buf_idx >= 2)
    return;

  if (dma_buf_idx < 16) {
    channel = SNIFFER_CHANNEL_CC1;
    sub_buf_idx = dma_buf_idx;
  } else {
    channel = SNIFFER_CHANNEL_CC2;
    sub_buf_idx = dma_buf_idx - 16;
  }

  tstamp_idx = (channel * 2) + (sub_buf_idx >> 3);
  off = sub_buf_idx * EP_PAYLOAD_SIZE;

  /* ── Use FROZEN snapshot — immune to ISR overwrite ── */
  seq_word = group_snap[tstamp_idx].seq_base | (sub_buf_idx & 7);

  ep_buf[usb_buf_idx][0] = (uint8_t)(seq_word & 0xFF);
  ep_buf[usb_buf_idx][1] = (uint8_t)(seq_word >> 8);
  ep_buf[usb_buf_idx][2] = (uint8_t)(group_snap[tstamp_idx].tstamp & 0xFF);
  ep_buf[usb_buf_idx][3] = (uint8_t)(group_snap[tstamp_idx].tstamp >> 8);

  memcpy(&ep_buf[usb_buf_idx][EP_PACKET_HEADER_SIZE], &samples[channel][off],
         EP_PAYLOAD_SIZE);
}
#endif
void sniffer_prepare_usb_packet(uint8_t usb_buf_idx, uint8_t dma_buf_idx) {
  uint8_t channel, sub_buf_idx, tstamp_idx;
  uint16_t off, seq_word;

  if (usb_buf_idx >= 2)
    return;

  if (dma_buf_idx < 16) {
    channel = SNIFFER_CHANNEL_CC1;
    sub_buf_idx = dma_buf_idx;
  } else {
    channel = SNIFFER_CHANNEL_CC2;
    sub_buf_idx = dma_buf_idx - 16;
  }

  tstamp_idx = (channel * 2) + (sub_buf_idx >> 3);
  off = sub_buf_idx * EP_PAYLOAD_SIZE;

  seq_word = sample_seq[tstamp_idx] | (sub_buf_idx & 7);

  ep_buf[usb_buf_idx][0] = (uint8_t)(seq_word & 0xFF);
  ep_buf[usb_buf_idx][1] = (uint8_t)(seq_word >> 8);
  ep_buf[usb_buf_idx][2] = (uint8_t)(sample_tstamp[tstamp_idx] & 0xFF);
  ep_buf[usb_buf_idx][3] = (uint8_t)(sample_tstamp[tstamp_idx] >> 8);

  memcpy(&ep_buf[usb_buf_idx][EP_PACKET_HEADER_SIZE], &samples[channel][off],
         EP_PAYLOAD_SIZE);
}
/* ─────────────────────────────────────────────────────────────────────────
 * sniffer_process_buffers — call from main loop while(1)
 * ─────────────────────────────────────────────────────────────────────────
 */
#if 0
void sniffer_process_buffers(void) {
  static uint8_t u = 0;

  /* Process one complete group (8 sub-buffers) at a time */
  for (uint8_t g = 0; g < 4; g++) {
    if (!group_snap[g].valid)
      continue;

    /* Determine which filled_dma bits belong to this group */
    uint8_t channel = g >> 1; /* 0=CC1, 1=CC2 */
    uint8_t half = g & 1;     /* 0=first, 1=second */
    uint32_t base_bit = channel * 16;
    uint32_t group_mask = (half == 0) ? (uint32_t)0x00FF << base_bit
                                      : (uint32_t)0xFF00 << base_bit;

    if (!(filled_dma & group_mask))
      continue;

    /* Send all 8 sub-buffers of this group */
    for (uint8_t s = 0; s < 8; s++) {
      uint8_t dma_buf_idx = (channel * 16) + (half * 8) + s;
      uint8_t bit = (channel * 16) + (half * 8) + s;

      if (!(filled_dma & (1u << bit)))
        continue;
      if (!free_usb)
        return; /* No USB buffer — retry next call */

      if (!(free_usb & (1u << u)))
        u = !u;

      sniffer_prepare_usb_packet(u, dma_buf_idx);
      atomic_clear_bit_u32(&free_usb, u);

      if (USB_Miru_Send_Packet(u) == 0) {
        atomic_clear_bit_u32(&filled_dma, bit);
        u = !u;
      } else {
        free_usb |= (1u << u); /* restore and stop */
        return;
      }
    }

    /* Entire group sent — invalidate snapshot */
    group_snap[g].valid = 0;
  }
}
#endif
void sniffer_process_buffers(void) {
  sniffer_task();
}

void sniffer_task(void) {
  static uint8_t u = 0;
  static uint8_t active_group = 0xFF;
  static uint8_t packet_idx = 0;
  static uint16_t active_seq_base = 0;
  static uint32_t active_tstamp32 = 0;
  uint8_t scanned;
  sniffer_dma_group_t group;

  while (filled_dma && free_usb) {
    if (active_group == 0xFF) {
      scanned = 0;
      active_group = 0;

      while (scanned < 4) {
        group = sniffer_get_group(active_group);
        if ((filled_dma & group.mask) == group.mask)
          break;

        active_group = (active_group + 1) & 3;
        scanned++;
      }

      if (scanned >= 4) {
        active_group = 0xFF;
        return;
      }

      packet_idx = 0;
      active_seq_base = snap_seq[group.tstamp_idx];
      active_tstamp32 = snap_tstamp32[group.tstamp_idx];
    }

    group = sniffer_get_group(active_group);

    if (sniffer_acquire_usb_buffer(&u))
      return;

    if (packet_idx < RX_EDGE_CHUNKS_PER_HALF)
      sniffer_prepare_edge_packet(u, &group, active_seq_base, active_tstamp32,
                                  packet_idx);
    else
      sniffer_prepare_analog_packet(u, active_tstamp32);

    if (sniffer_submit_usb_buffer(u, &u))
      return;

    packet_idx++;

    if (packet_idx > RX_EDGE_CHUNKS_PER_HALF) {
      atomic_clear_mask_u32(&filled_dma, group.mask);

      active_group = 0xFF;
      packet_idx = 0;
    }
  }
}

/* ─────────────────────────────────────────────────────────────────────────
 * sniffer_init
 * ─────────────────────────────────────────────────────────────────────────
 */
void sniffer_init(void) {
  filled_dma = 0;
  free_usb = 3;
  seq = 0;
  overflow_count = 0;
  memset(samples, 0, sizeof(samples));
  memset(ep_buf, 0, sizeof(ep_buf));
  memset((void *)sample_tstamp, 0, sizeof(sample_tstamp));
  memset((void *)sample_tstamp32, 0, sizeof(sample_tstamp32));
  memset((void *)sample_seq, 0, sizeof(sample_seq));
  memset((void *)snap_seq, 0, sizeof(snap_seq));
  memset((void *)snap_tstamp, 0, sizeof(snap_tstamp));
  memset((void *)snap_tstamp32, 0, sizeof(snap_tstamp32));
}

/* ─────────────────────────────────────────────────────────────────────────
 * sniffer_start_capture
 *
 * Architecture (matches Twinkie exactly):
 *
 *  TIM1_CC1 edge → DMA request → DMA1 Ch6 → reads CCR1 → samples[0]
 *  TIM1_CC2 match(0xFF) → DMA request → DMA1 Ch6 → reads CCR1 (stale)
 *                                                  → samples[0]
 *
 *  TIM2_CC4 edge → DMA request → DMA1 Ch7 → reads CCR4 → samples[1]
 *  TIM2_CC2 match(0xFF) → DMA request → DMA1 Ch7 → reads CCR4 (stale)
 *                                                  → samples[1]
 *
 *  Both DMA requests per channel share ONE DMA channel (Ch6 or Ch7).
 *  The CPAR (source register) never changes — always reads the IC CCRx.
 *  The overflow sentinel writes the stale CCRx value into samples[].
 *  This is what makes host-side timing reconstruction work.
 * ─────────────────────────────────────────────────────────────────────────
 */
void sniffer_start_capture(void) {

  /* ── 1. SYSCFG DMA remap ─────────────────────────────────────────── */
  /* Bit 28: routes TIM1_CC1 and TIM1_CC2 DMA requests → DMA1 Ch6      */
  /* TIM2_CC2 and TIM2_CC4 are already on Ch7 by default, no remap      */
  SYSCFG->CFGR1 |= (1u << 28);

  /* ── 2. Set CC2 compare value = 0xFF on both timers ─────────────── */
  /* CC2 fires a DMA request every time timer reaches 0xFF (overflow)   */
  /* CC2 is in output-compare mode (no pin output), enabled via CCER    */
  TIM1->CCR2 = 0xFF;
  TIM2->CCR2 = 0xFF;

  /* ── 3. Start IC DMA ─────────────────────────────────────────────── */
  /* HAL_TIM_IC_Start_DMA():                                            */
  /*   - Sets DMA CPAR = &TIMx->CCRy  (CCR1 for TIM1, CCR4 for TIM2)   */
  /*   - Sets DMA CMAR = samples[x]                                     */
  /*   - Sets DMA CNDTR = RX_COUNT                                      */
  /*   - Enables CCxDE bit in DIER                                      */
  /*   - Starts DMA in circular mode on Ch6 / Ch7                       */
  if (HAL_TIM_IC_Start_DMA(&htim1, TIM_CHANNEL_1, (uint32_t *)samples[0],
                           RX_COUNT) != HAL_OK) {
    Error_Handler();
  }
  if (HAL_TIM_IC_Start_DMA(&htim2, TIM_CHANNEL_4, (uint32_t *)samples[1],
                           RX_COUNT) != HAL_OK) {
    Error_Handler();
  }

  /* ── 4. Enable CC2 DMA request (overflow sentinel) ──────────────── */
  /* CC2DE bit → TIM1_CC2/TIM2_CC2 DMA requests fire to Ch6/Ch7        */
  /* DMA CPAR is still pointing to CCR1/CCR4 — reads stale edge value   */
  __HAL_TIM_ENABLE_DMA(&htim1, TIM_DMA_CC2);
  __HAL_TIM_ENABLE_DMA(&htim2, TIM_DMA_CC2);

  /* ── 5. Enable CC2 compare output (no pin, just enables compare) ─── */
  TIM1->CCER |= TIM_CCER_CC2E;
  TIM2->CCER |= TIM_CCER_CC2E;

  memset(samples[0], 0, RX_COUNT);
  memset(samples[1], 0, RX_COUNT);

  /* ── 6. Start base timers ────────────────────────────────────────── */
  HAL_TIM_Base_Start(&htim1);
  HAL_TIM_Base_Start(&htim2);

  /* ── NOT needed / must NOT exist: ───────────────────────────────── */
  /* hdma_tim1_up, hdma_tim2_up — no separate overflow DMA              */
  /* overflow_markers_cc1/cc2   — no separate overflow buffer           */
  /* HAL_DMA_Start_IT()         — only one DMA per channel              */
  /* __HAL_TIM_ENABLE_DMA(TIM_DMA_UPDATE) — not needed                 */
}

/* ─────────────────────────────────────────────────────────────────────────
 * HAL Timer Callbacks (called from DMA1_Ch6/Ch7 IRQ via HAL dispatch)
 * ─────────────────────────────────────────────────────────────────────────
 */

void HAL_TIM_IC_CaptureHalfCpltCallback(TIM_HandleTypeDef *htim) {
  /* DMA HTIF: first half of samples[] filled → sub-buffers 0-7 */
  if (htim->Instance == TIM1)
    sniffer_process_dma_buffer(SNIFFER_CHANNEL_CC1, 0);
  else if (htim->Instance == TIM2)
    sniffer_process_dma_buffer(SNIFFER_CHANNEL_CC2, 0);
}

void HAL_TIM_IC_CaptureCallback(TIM_HandleTypeDef *htim) {
  /* DMA TCIF: second half of samples[] filled → sub-buffers 8-15 */
  if (htim->Instance == TIM1)
    sniffer_process_dma_buffer(SNIFFER_CHANNEL_CC1, 1);
  else if (htim->Instance == TIM2)
    sniffer_process_dma_buffer(SNIFFER_CHANNEL_CC2, 1);
}

/* ── Accessor helpers ── */
uint8_t sniffer_get_dma_status() { return (filled_dma != 0); }

uint8_t *sniffer_get_usb_buffer(uint8_t idx) {
  return (idx < 2) ? ep_buf[idx] : NULL;
}

uint32_t sniffer_get_free_usb_status(void) { return free_usb; }
void sniffer_set_free_usb_status(uint32_t s) { free_usb = s; }
uint32_t sniffer_get_overflow_count(void) { return overflow_count; }
void sniffer_reset_overflow_count(void) { overflow_count = 0; }
