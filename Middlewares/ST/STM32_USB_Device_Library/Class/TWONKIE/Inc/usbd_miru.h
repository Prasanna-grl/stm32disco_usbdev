/**
******************************************************************************
* @file : usbd_miru.h
* @brief : Header for usbd_miru.c file - PD Watt Miru C device
******************************************************************************
* @attention
*
* Copyright (c) 2026 STMicroelectronics.
* All rights reserved.
*
******************************************************************************
*/

#ifndef __USBD_MIRU_H
#define __USBD_MIRU_H

#ifdef __cplusplus
extern "C" {
#endif

/* Includes ------------------------------------------------------------------*/
#include "usbd_ioreq.h"

/** @defgroup usbd_miru_Exported_Defines
 * @{
 */

/* Miru Interface Numbers */
#define MIRU_INTERFACE_DATA 0x00 // Single interface

/* Miru Endpoint Addresses */
#define MIRU_EP_DATA_IN 0x81  // EP1 IN - for streaming data to host
#define MIRU_EP_DATA_OUT 0x01 // EP1 OUT - for commands from host

/* Endpoint Packet Sizes */
#define MIRU_DATA_HS_MAX_PACKET_SIZE 512U /* High Speed */
#define MIRU_DATA_FS_MAX_PACKET_SIZE 64U  /* Full Speed */

#define MIRU_DATA_HS_IN_PACKET_SIZE MIRU_DATA_HS_MAX_PACKET_SIZE
#define MIRU_DATA_HS_OUT_PACKET_SIZE MIRU_DATA_HS_MAX_PACKET_SIZE
#define MIRU_DATA_FS_IN_PACKET_SIZE MIRU_DATA_FS_MAX_PACKET_SIZE
#define MIRU_DATA_FS_OUT_PACKET_SIZE MIRU_DATA_FS_MAX_PACKET_SIZE

/* Configuration Descriptor Size: 9 (config) + 9 (interface) + 7 + 7 (endpoints)
 * = 32 */
#define USB_MIRU_CONFIG_DESC_SIZ 32U

/* String Indices */
#define MIRU_STR_INTERFACE_IDX 4U

/**
 * @}
 */

/** @defgroup USBD_MIRU_HandleTypeDef
 * @brief Miru interface handle
 */
typedef struct {
  /* Data interface buffers */
  uint8_t TxBuffer[MIRU_DATA_FS_MAX_PACKET_SIZE];
  uint8_t RxBuffer[MIRU_DATA_FS_MAX_PACKET_SIZE];
  uint32_t TxLength;
  uint32_t RxLength;
  __IO uint32_t TxState;
  __IO uint32_t RxState;
} USBD_MIRU_HandleTypeDef;

/**
 * @}
 */

/* Exported variables */
extern USBD_ClassTypeDef USBD_MIRU;
#define USBD_MIRU_CLASS &USBD_MIRU

/* Exported functions */
uint8_t USBD_MIRU_DataTransmit(USBD_HandleTypeDef *pdev, uint8_t *pbuf,
                               uint16_t length);
uint8_t USBD_MIRU_ReceivePacket(USBD_HandleTypeDef *pdev);

#ifdef __cplusplus
}
#endif

#endif /* __USBD_MIRU_H */
