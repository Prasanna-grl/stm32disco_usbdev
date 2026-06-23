/**
******************************************************************************
* @file : usb_miru_if.h
* @brief : Header for usb_miru_if.c file.
******************************************************************************
*/

#ifndef __USB_MIRU_IF_H__
#define __USB_MIRU_IF_H__

#ifdef __cplusplus
extern "C" {
#endif

#include "usbd_miru.h"

/* Transmit function for streaming data to host */
uint8_t USB_Miru_Transmit_Data(uint8_t *Buf, uint16_t Len);

/* Callback prototype for received commands */
uint8_t USBD_MIRU_DataReceived(uint8_t *Buf, uint32_t Len);

#ifdef __cplusplus
}
#endif

#endif /* __USB_MIRU_IF_H__ */
