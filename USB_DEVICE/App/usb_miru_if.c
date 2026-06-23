/**
******************************************************************************
* @file : usb_miru_if.c
* @brief : Miru interface callbacks
******************************************************************************
*/

#include "usb_device_app.h"
#include "usb_miru_if.h"
#include "usbd_miru.h"

extern USBD_HandleTypeDef hUsbDeviceFS;

/**
 * @brief Transmit streaming data to host via IN endpoint
 */
uint8_t USB_Miru_Transmit_Data(uint8_t *Buf, uint16_t Len) {
  uint8_t result = USBD_OK;
  result = USBD_MIRU_DataTransmit(&hUsbDeviceFS, Buf, Len);
  return result;
}

/**
 * @brief Miru data received callback (commands from host via OUT endpoint)
 */
uint8_t USBD_MIRU_DataReceived(uint8_t *Buf, uint32_t Len) {
  /* Call external handler */
  extern void USB_Command_Handler(uint8_t * buf, uint32_t len);
  USB_Command_Handler(Buf, Len);

  /* Prepare to receive next packet */
  USBD_MIRU_ReceivePacket(&hUsbDeviceFS);

  return (uint8_t)USBD_OK;
}
