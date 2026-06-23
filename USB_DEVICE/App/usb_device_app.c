/**
 * @file usb_device_app.c
 * @brief Integration between USB Device Library and Sniffer module
 */

#include "sniffer.h"
#include "usb_device.h"
#include "usbd_miru.h"
#include <stdio.h>
#include <string.h>

extern USBD_HandleTypeDef hUsbDeviceFS;

static uint8_t current_tx_buffer = 0xFF;

/**
 * @brief Send PD sniffer packet via USB IN endpoint
 */
uint8_t USB_Miru_Send_Packet(uint8_t buffer_idx) {
  if (buffer_idx >= 2) {
    return 1;
  }

  uint8_t *pkt_buffer = sniffer_get_usb_buffer(buffer_idx);
  if (pkt_buffer == NULL) {
    return 1;
  }

  /* Transmit via Data IN endpoint */
  if (USBD_MIRU_DataTransmit(&hUsbDeviceFS, pkt_buffer, 64) == USBD_OK) {
    current_tx_buffer = buffer_idx;
    return 0;
  }

  return 1;
}

/**
 * @brief Callback when transmission completes
 */
void USB_DataIn_TxComplete_Callback(void) {
  HAL_GPIO_TogglePin(GPIOC, GPIO_PIN_3);
  if (current_tx_buffer < 2) {
    uint32_t free_status = sniffer_get_free_usb_status();
    free_status |= (1 << current_tx_buffer);
    sniffer_set_free_usb_status(free_status);
    current_tx_buffer = 0xFF;
  }
}

/**
 * @brief Process commands received from host via OUT endpoint
 */
void USB_Command_Handler(uint8_t *buf, uint32_t len) {
  char response[64];
  uint16_t resp_len = 0;

  /* Null-terminate */
  if (len < sizeof(response) - 1) {
    buf[len] = '\0';
  } else {
    buf[sizeof(response) - 2] = '\0';
    len = sizeof(response) - 2;
  }

  /* Parse commands */
  if (strncmp((char *)buf, "start", 5) == 0) {
    sniffer_start_capture();
    snprintf(response, sizeof(response), "Sniffer started\r\n");
    resp_len = strlen(response);
  } else if (strncmp((char *)buf, "stop", 4) == 0) {
    snprintf(response, sizeof(response), "Sniffer stopped\r\n");
    resp_len = strlen(response);
  } else if (strncmp((char *)buf, "status", 6) == 0) {
    uint32_t overflow = sniffer_get_overflow_count();
    snprintf(response, sizeof(response), "Overflow: %lu\r\n", overflow);
    resp_len = strlen(response);
  } else if (strncmp((char *)buf, "version", 7) == 0) {
    snprintf(response, sizeof(response), "Miru C v1.0\r\n");
    resp_len = strlen(response);
  } else {
    snprintf(response, sizeof(response), "Unknown: %s\r\n", (char *)buf);
    resp_len = strlen(response);
  }

  /* Send response back via IN endpoint */
  if (resp_len > 0) {
    USBD_MIRU_DataTransmit(&hUsbDeviceFS, (uint8_t *)response, resp_len);
  }
}
