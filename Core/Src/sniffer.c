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
static volatile uint16_t sample_seq[4];
/* Add to sniffer.c globals: */
static volatile uint16_t snap_seq[4];    /* frozen copy of sample_seq    */
static volatile uint16_t snap_tstamp[4]; /* frozen copy of sample_tstamp */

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

/* ── Cortex-M0 atomic helper (no LDREX/STREX on M0) ── */
static inline void atomic_clear_bit_u32(volatile uint32_t *reg, uint8_t bit) {
  uint32_t primask = __get_PRIMASK();
  __disable_irq();
  *reg &= ~(1u << bit);
  __set_PRIMASK(primask);
}

/* ─────────────────────────────────────────────────────────────────────────
 * Timestamp
 * Use SysTick — descending counter, (LOAD - VAL) gives elapsed ticks
 * ───────────────────────────────────────────────────────────────────────── */
static inline uint16_t get_timestamp(void) {
  return (uint16_t)(SysTick->LOAD - SysTick->VAL);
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
  uint16_t sq = ((seq++ << 3) & 0x0FF8) | ((uint16_t)channel << 12);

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
  uint16_t sq = ((seq++ << 3) & 0x0FF8) | ((uint16_t)channel << 12);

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

  sample_seq[tstamp_idx] = sq;
  sample_tstamp[tstamp_idx] = ts;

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
  static uint8_t d = 0;
  static uint8_t u = 0;
  uint8_t scanned;

  while (filled_dma && free_usb) {

    /* Find next filled DMA sub-buffer with safety guard */
    scanned = 0;
    while (!(filled_dma & (1u << d))) {
      d = (d + 1) & 31;
      if (++scanned >= 32)
        return; /* filled_dma changed under us */
    }

    /* Find available USB buffer */
    if (!(free_usb & (1u << u)))
      u = !u;
    if (!(free_usb & (1u << u)))
      return; /* neither buffer free */

    sniffer_prepare_usb_packet(u, d);
    atomic_clear_bit_u32(&free_usb, u);

    if (USB_Miru_Send_Packet(u) == 0) {
      atomic_clear_bit_u32(&filled_dma, d);
      u = !u;
    } else {
      /* USB busy — restore free_usb and back off */
      free_usb |= (1u << u);
      break;
    }
  }
}

void sniffer_task(void) {
  static uint8_t u = 0;
  static uint8_t d = 0;
  static uint16_t off = 0; /* ← tracks position inside samples[d>>4] */
  uint8_t scanned;

  while (filled_dma && free_usb) {

    /* ── Find next filled sub-buffer ──────────────────────────────── */
    /* Advance off in lockstep with d — same as original sniffer_task  */
    scanned = 0;
    while (!(filled_dma & (1u << d))) {
      d = (d + 1) & 31;
      off += EP_PAYLOAD_SIZE;
      if (off >= RX_COUNT)
        off = 0; /* wraps at channel boundary */
      if (++scanned >= 32)
        return; /* safety guard              */
    }

    /* ── Find free USB buffer ─────────────────────────────────────── */
    if (!(free_usb & (1u << u)))
      u = !u;
    if (!(free_usb & (1u << u)))
      return;

    /* ── Build packet header — direct port of original ───────────── */
    /* Original: ep_buf[u][0] = sample_seq[d >> 3] | (d & 7);        */
    /*           ep_buf[u][1] = sample_tstamp[d >> 3];                */
    /* HAL: ep_buf is uint8_t, so split 16-bit words into bytes       */
    uint16_t seq_word = snap_seq[d >> 3] | (d & 7);
    ep_buf[u][0] = (uint8_t)(seq_word & 0xFF);
    ep_buf[u][1] = (uint8_t)(seq_word >> 8);
    ep_buf[u][2] = (uint8_t)(snap_tstamp[d >> 3] & 0xFF);
    ep_buf[u][3] = (uint8_t)(snap_tstamp[d >> 3] >> 8);

    /* ── Payload — direct port of original ──────────────────────── */
    /* Original: memcpy_to_usbram(..., samples[d >> 4] + off, ...)   */
    /* HAL: regular memcpy into ep_buf, USB stack handles transfer    */

    memcpy(&ep_buf[u][EP_PACKET_HEADER_SIZE], &samples[d >> 4][off],
           EP_PAYLOAD_SIZE);

    /* ── Send ───────────────────────────────────────────────────── */
    atomic_clear_bit_u32(&free_usb, u);

    if (USB_Miru_Send_Packet(u) == 0) {
      /* Original uses atomic_clear — match it */
      atomic_clear_bit_u32(&filled_dma, d);
      u = !u;
    } else {
      free_usb |= (1u << u); /* restore and back off */
      break;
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
  memset((void *)sample_seq, 0, sizeof(sample_seq));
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
