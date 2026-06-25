/*
 * Sniffer Module Header
 * USB PD Sniffer for CC1 and CC2 capture
 */

#ifndef SNIFFER_H
#define SNIFFER_H

#include "stm32f0xx_hal.h"
#include <stdint.h>

/* Sniffer Configuration */
#define EP_BUF_SIZE 64
#define EP_PACKET_HEADER_SIZE 8
#define EP_EDGE_PAYLOAD_SIZE 56
#define EP_TAIL_ANALOG_SIZE 10
#define EP_ANALOG_PACKET_MARKER 0x20
#define EP_PAYLOAD_SIZE EP_EDGE_PAYLOAD_SIZE
#define RX_EDGE_CHUNKS_PER_HALF 8
#define RX_COUNT (2 * RX_EDGE_CHUNKS_PER_HALF * EP_EDGE_PAYLOAD_SIZE)
#define RX_HALF_COUNT (RX_COUNT / 2)
#define RX_CLOCK_DIV 19                 // (20 - 1) for 2.4 MHz
#define TIMER_CLOCK_FREQ 48000000U

/* Channel definitions */
#define SNIFFER_CHANNEL_CC1 0
#define SNIFFER_CHANNEL_CC2 1

/* External handles (defined in main.c) */
extern TIM_HandleTypeDef htim1;
extern TIM_HandleTypeDef htim2;
extern DMA_HandleTypeDef hdma_tim1_ch1;
extern DMA_HandleTypeDef hdma_tim2_ch4;
extern DMA_HandleTypeDef hdma_tim1_up;
extern DMA_HandleTypeDef hdma_tim2_up;
extern COMP_HandleTypeDef hcomp1;
extern COMP_HandleTypeDef hcomp2;

/* Sniffer buffer access functions */
uint8_t *sniffer_get_usb_buffer(uint8_t buf_idx);
uint32_t sniffer_get_free_usb_status(void);
uint8_t sniffer_get_dma_status(void);
void sniffer_set_free_usb_status(uint32_t status);

/* Sniffer initialization and control */
void sniffer_init(void);
void sniffer_start_capture(void);
void sniffer_task(void);
void sniffer_process_buffers(void);

/* Buffer management */
void sniffer_process_dma_buffer(uint8_t channel, uint8_t buffer_idx);
void sniffer_prepare_usb_packet(uint8_t usb_buf_idx, uint8_t dma_buf_idx);

/* Status and statistics */
uint32_t sniffer_get_overflow_count(void);
void sniffer_reset_overflow_count(void);

#endif /* SNIFFER_H */
