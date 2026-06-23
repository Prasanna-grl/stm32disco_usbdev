/**
******************************************************************************
* @file : usbd_miru.c
* @brief : PD Watt Miru C USB device class implementation
******************************************************************************
*/

#include "usbd_miru.h"
#include "usbd_ctlreq.h"
#include <stdio.h>
#include <string.h>

/* Private function prototypes -----------------------------------------------*/
static uint8_t USBD_MIRU_Init(USBD_HandleTypeDef *pdev, uint8_t cfgidx);
static uint8_t USBD_MIRU_DeInit(USBD_HandleTypeDef *pdev, uint8_t cfgidx);
static uint8_t USBD_MIRU_Setup(USBD_HandleTypeDef *pdev,
                               USBD_SetupReqTypedef *req);
static uint8_t USBD_MIRU_DataIn(USBD_HandleTypeDef *pdev, uint8_t epnum);
static uint8_t USBD_MIRU_DataOut(USBD_HandleTypeDef *pdev, uint8_t epnum);
static uint8_t USBD_MIRU_EP0_RxReady(USBD_HandleTypeDef *pdev);
static uint8_t *USBD_MIRU_GetFSCfgDesc(uint16_t *length);
static uint8_t *USBD_MIRU_GetDeviceQualifierDescriptor(uint16_t *length);

/* Weak callback declarations */
uint8_t USBD_MIRU_DataReceived(uint8_t *Buf, uint32_t Len)
    __attribute__((weak));

/* USB Device Qualifier Descriptor */
__ALIGN_BEGIN static uint8_t
    USBD_MIRU_DeviceQualifierDesc[USB_LEN_DEV_QUALIFIER_DESC] __ALIGN_END = {
        USB_LEN_DEV_QUALIFIER_DESC,
        USB_DESC_TYPE_DEVICE_QUALIFIER,
        0x00,
        0x02,
        0x00,
        0x00,
        0x00,
        0x40,
        0x01,
        0x00,
};

/* Miru interface class callbacks structure */
USBD_ClassTypeDef USBD_MIRU = {
    USBD_MIRU_Init,
    USBD_MIRU_DeInit,
    USBD_MIRU_Setup,
    NULL, /* EP0_TxSent */
    USBD_MIRU_EP0_RxReady,
    USBD_MIRU_DataIn,
    USBD_MIRU_DataOut,
    NULL, /* SOF */
    NULL, /* IsoINIncomplete */
    NULL, /* IsoOUTIncomplete */
    USBD_MIRU_GetFSCfgDesc,
    USBD_MIRU_GetFSCfgDesc,
    USBD_MIRU_GetFSCfgDesc,
    USBD_MIRU_GetDeviceQualifierDescriptor,
};

/* USB MIRU device Configuration Descriptor */
/* USB MIRU device Configuration Descriptor */
__ALIGN_BEGIN static uint8_t
    USBD_MIRU_CfgFSDesc[USB_MIRU_CONFIG_DESC_SIZ] __ALIGN_END = {
        /* Configuration Descriptor - 9 bytes */
        0x09,                        /* bLength */
        USB_DESC_TYPE_CONFIGURATION, /* bDescriptorType */
        USB_MIRU_CONFIG_DESC_SIZ,    /* wTotalLength: 32 bytes */
        0x00, 0x01,                  /* bNumInterfaces: 1 */
        0x01,                        /* bConfigurationValue: 1 */
        0x03,                        /* iConfiguration: Index 3 = "1.02" */
        0x80,                        /* bmAttributes: Bus powered */
        0xFA,                        /* MaxPower 500 mA */

        /* Interface Descriptor - 9 bytes */
        0x09,                    /* bLength */
        USB_DESC_TYPE_INTERFACE, /* bDescriptorType */
        0x00,                    /* bInterfaceNumber: 0 */
        0x00,                    /* bAlternateSetting: 0 */
        0x02,                    /* bNumEndpoints: 2 */
        0xFF,                    /* bInterfaceClass: Vendor Specific */
        0xFF,                    /* bInterfaceSubClass: Vendor Specific */
        0x00,                    /* bInterfaceProtocol: Vendor Specific */
        0x04,                    /* iInterface: Index 4 = "PD Watt Miru C" */

        /* Endpoint 1 IN - 7 bytes */
        0x07,                   /* bLength */
        USB_DESC_TYPE_ENDPOINT, /* bDescriptorType */
        0x81,                   /* bEndpointAddress: EP1 IN */
        0x02,                   /* bmAttributes: Bulk */
        LOBYTE(MIRU_DATA_FS_MAX_PACKET_SIZE),
        HIBYTE(MIRU_DATA_FS_MAX_PACKET_SIZE), 0x00, /* bInterval */

        /* Endpoint 1 OUT - 7 bytes */
        0x07,                   /* bLength */
        USB_DESC_TYPE_ENDPOINT, /* bDescriptorType */
        0x01,                   /* bEndpointAddress: EP1 OUT */
        0x02,                   /* bmAttributes: Bulk */
        LOBYTE(MIRU_DATA_FS_MAX_PACKET_SIZE),
        HIBYTE(MIRU_DATA_FS_MAX_PACKET_SIZE), 0x00, /* bInterval */
};

/**
 * @brief USBD_MIRU_Init - Initialize the Miru interface
 */
static uint8_t USBD_MIRU_Init(USBD_HandleTypeDef *pdev, uint8_t cfgidx) {
  UNUSED(cfgidx);
  USBD_MIRU_HandleTypeDef *hmiru;

  /* Allocate MIRU structure */
  hmiru =
      (USBD_MIRU_HandleTypeDef *)USBD_malloc(sizeof(USBD_MIRU_HandleTypeDef));
  if (hmiru == NULL) {
    pdev->pClassData = NULL;
    return (uint8_t)USBD_FAIL;
  }

  pdev->pClassData = (void *)hmiru;

  /* Open Data endpoints */
  USBD_LL_OpenEP(pdev, MIRU_EP_DATA_IN, USBD_EP_TYPE_BULK,
                 MIRU_DATA_FS_IN_PACKET_SIZE);
  pdev->ep_in[MIRU_EP_DATA_IN & 0xFU].is_used = 1U;

  USBD_LL_OpenEP(pdev, MIRU_EP_DATA_OUT, USBD_EP_TYPE_BULK,
                 MIRU_DATA_FS_OUT_PACKET_SIZE);
  pdev->ep_out[MIRU_EP_DATA_OUT & 0xFU].is_used = 1U;

  /* Initialize Tx/Rx states */
  hmiru->TxState = 0U;
  hmiru->RxState = 0U;

  /* Prepare Out endpoint to receive data */
  USBD_LL_PrepareReceive(pdev, MIRU_EP_DATA_OUT, hmiru->RxBuffer,
                         MIRU_DATA_FS_OUT_PACKET_SIZE);

  return (uint8_t)USBD_OK;
}

/**
 * @brief USBD_MIRU_DeInit - DeInitialize the Miru layer
 */
static uint8_t USBD_MIRU_DeInit(USBD_HandleTypeDef *pdev, uint8_t cfgidx) {
  UNUSED(cfgidx);

  /* Close endpoints */
  USBD_LL_CloseEP(pdev, MIRU_EP_DATA_IN);
  pdev->ep_in[MIRU_EP_DATA_IN & 0xFU].is_used = 0U;

  USBD_LL_CloseEP(pdev, MIRU_EP_DATA_OUT);
  pdev->ep_out[MIRU_EP_DATA_OUT & 0xFU].is_used = 0U;

  /* Free allocated memory */
  if (pdev->pClassData != NULL) {
    USBD_free(pdev->pClassData);
    pdev->pClassData = NULL;
  }

  return (uint8_t)USBD_OK;
}

/**
 * @brief USBD_MIRU_Setup - Handle the Setup requests
 */
static uint8_t USBD_MIRU_Setup(USBD_HandleTypeDef *pdev,
                               USBD_SetupReqTypedef *req) {
  USBD_MIRU_HandleTypeDef *hmiru = (USBD_MIRU_HandleTypeDef *)pdev->pClassData;
  uint16_t status_info = 0U;
  uint8_t ifalt = 0U;
  USBD_StatusTypeDef ret = USBD_OK;

  if (hmiru == NULL) {
    return (uint8_t)USBD_FAIL;
  }

  switch (req->bmRequest & USB_REQ_TYPE_MASK) {
  case USB_REQ_TYPE_CLASS:
    if (req->wLength != 0U) {
      USBD_CtlError(pdev, req);
      ret = USBD_FAIL;
    }
    break;

  case USB_REQ_TYPE_STANDARD:
    switch (req->bRequest) {
    case USB_REQ_GET_STATUS:
      if (pdev->dev_state == USBD_STATE_CONFIGURED) {
        USBD_CtlSendData(pdev, (uint8_t *)&status_info, 2U);
      } else {
        USBD_CtlError(pdev, req);
        ret = USBD_FAIL;
      }
      break;

    case USB_REQ_GET_INTERFACE:
      if (pdev->dev_state == USBD_STATE_CONFIGURED) {
        USBD_CtlSendData(pdev, &ifalt, 1U);
      } else {
        USBD_CtlError(pdev, req);
        ret = USBD_FAIL;
      }
      break;

    case USB_REQ_SET_INTERFACE:
      if (pdev->dev_state != USBD_STATE_CONFIGURED) {
        USBD_CtlError(pdev, req);
        ret = USBD_FAIL;
      }
      break;

    case USB_REQ_CLEAR_FEATURE:
      break;

    default:
      USBD_CtlError(pdev, req);
      ret = USBD_FAIL;
      break;
    }
    break;

  default:
    USBD_CtlError(pdev, req);
    ret = USBD_FAIL;
    break;
  }

  return (uint8_t)ret;
}

/**
 * @brief USBD_MIRU_DataIn - Data sent on non-control IN endpoint
 */
static uint8_t USBD_MIRU_DataIn(USBD_HandleTypeDef *pdev, uint8_t epnum) {
  USBD_MIRU_HandleTypeDef *hmiru;

  if (pdev->pClassData == NULL) {
    return (uint8_t)USBD_FAIL;
  }

  hmiru = (USBD_MIRU_HandleTypeDef *)pdev->pClassData;

  if ((pdev->ep_in[epnum & 0xFU].total_length > 0U) &&
      ((pdev->ep_in[epnum & 0xFU].total_length %
        pdev->ep_in[epnum & 0xFU].maxpacket) == 0U)) {
    pdev->ep_in[epnum & 0xFU].total_length = 0U;
    (void)USBD_LL_Transmit(pdev, epnum, NULL, 0U);
  } else {
    /* Check which endpoint completed transmission */
    if ((epnum & 0x7F) == (MIRU_EP_DATA_IN & 0x7F)) {
      hmiru->TxState = 0U;

      /* Notify application that transmission is complete */
      extern void USB_DataIn_TxComplete_Callback(void);
      USB_DataIn_TxComplete_Callback();
    }
  }

  return (uint8_t)USBD_OK;
}

/**
 * @brief USBD_MIRU_DataOut - Data received on non-control Out endpoint
 */
static uint8_t USBD_MIRU_DataOut(USBD_HandleTypeDef *pdev, uint8_t epnum) {
  USBD_MIRU_HandleTypeDef *hmiru;
  uint32_t RxLength;

  if (pdev->pClassData == NULL) {
    return (uint8_t)USBD_FAIL;
  }

  hmiru = (USBD_MIRU_HandleTypeDef *)pdev->pClassData;

  /* Get the received data length */
  RxLength = USBD_LL_GetRxDataSize(pdev, epnum);

  /* Check which endpoint received data */
  if (epnum == MIRU_EP_DATA_OUT) {
    hmiru->RxLength = RxLength;
    hmiru->RxState = 1U;

    /* Call user callback */
    USBD_MIRU_DataReceived(hmiru->RxBuffer, RxLength);
  }

  return (uint8_t)USBD_OK;
}

/**
 * @brief USBD_MIRU_EP0_RxReady - Handle EP0 Rx Ready event
 */
static uint8_t USBD_MIRU_EP0_RxReady(USBD_HandleTypeDef *pdev) {
  return (uint8_t)USBD_OK;
}

/**
 * @brief USBD_MIRU_GetFSCfgDesc - Return configuration descriptor
 */
static uint8_t *USBD_MIRU_GetFSCfgDesc(uint16_t *length) {
  *length = (uint16_t)sizeof(USBD_MIRU_CfgFSDesc);
  return USBD_MIRU_CfgFSDesc;
}

/**
 * @brief USBD_MIRU_GetDeviceQualifierDescriptor - Return Device Qualifier
 * descriptor
 */
static uint8_t *USBD_MIRU_GetDeviceQualifierDescriptor(uint16_t *length) {
  *length = (uint16_t)sizeof(USBD_MIRU_DeviceQualifierDesc);
  return USBD_MIRU_DeviceQualifierDesc;
}

/**
 * @brief USBD_MIRU_DataTransmit - Transmit data on Data interface (streaming to
 * host)
 */
uint8_t USBD_MIRU_DataTransmit(USBD_HandleTypeDef *pdev, uint8_t *pbuf,
                               uint16_t length) {
  USBD_MIRU_HandleTypeDef *hmiru;

  if (pdev->pClassData == NULL) {
    return (uint8_t)USBD_FAIL;
  }

  hmiru = (USBD_MIRU_HandleTypeDef *)pdev->pClassData;

  if (hmiru->TxState != 0U) {
    return (uint8_t)USBD_BUSY;
  }

  /* Transmit packet */
  USBD_LL_Transmit(pdev, MIRU_EP_DATA_IN, pbuf, length);

  /* Tx Transfer in progress */
  hmiru->TxState = 1U;

  return (uint8_t)USBD_OK;
}

/**
 * @brief USBD_MIRU_ReceivePacket - Prepare Out endpoint to receive next packet
 */
uint8_t USBD_MIRU_ReceivePacket(USBD_HandleTypeDef *pdev) {
  USBD_MIRU_HandleTypeDef *hmiru;

  if (pdev->pClassData == NULL) {
    return (uint8_t)USBD_FAIL;
  }

  hmiru = (USBD_MIRU_HandleTypeDef *)pdev->pClassData;

  if (pdev->dev_state == USBD_STATE_CONFIGURED) {
    /* Prepare Out endpoint to receive next packet */
    USBD_LL_PrepareReceive(pdev, MIRU_EP_DATA_OUT, hmiru->RxBuffer,
                           MIRU_DATA_FS_OUT_PACKET_SIZE);
  }

  return (uint8_t)USBD_OK;
}

/**
 * @brief USBD_MIRU_DataReceived - Weak callback for data received
 */
uint8_t USBD_MIRU_DataReceived(uint8_t *Buf, uint32_t Len) {
  /* Call external handler */
  extern void USB_Command_Handler(uint8_t * buf, uint32_t len);
  USB_Command_Handler(Buf, Len);

  /* Prepare to receive next packet */
  extern USBD_HandleTypeDef hUsbDeviceFS;
  USBD_MIRU_ReceivePacket(&hUsbDeviceFS);

  return (uint8_t)USBD_OK;
}
