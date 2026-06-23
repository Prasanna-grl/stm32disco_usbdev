/* USER CODE BEGIN Header */
/**
 ******************************************************************************
 * @file           : usbd_desc.c
 * @version        : v2.0_Cube
 * @brief          : USB device descriptors for PD Watt Miru C
 ******************************************************************************
 */
/* USER CODE END Header */

#include "usbd_desc.h"
#include "usbd_conf.h"
#include "usbd_core.h"

// #define GRL
/* Private defines -----------------------------------------------------------*/
#ifdef GRL
#define USBD_VID 0x227F
#define USBD_PID_FS 0x0009
#define USBD_LANGID_STRING 1033
#define USBD_MANUFACTURER_STRING "Granite River Labs US Solutions Corp."
#define USBD_PRODUCT_STRING_FS "Thunder"
#define USBD_CONFIGURATION_STRING_FS "thunder_v0.0.1"
#define USBD_INTERFACE_STRING_FS "USB-PD Sniffer"
#define USBD_SERIALNUMBER_STRING_FS "2036323055465710002E0026"
#else
#define USBD_VID 0x095B
#define USBD_PID_FS 0x5000
#define USBD_LANGID_STRING 1033
#define USBD_MANUFACTURER_STRING "Media Logic, corp."
#define USBD_PRODUCT_STRING_FS "PD Watt Miru C"
#define USBD_CONFIGURATION_STRING_FS "1.02"
#define USBD_INTERFACE_STRING_FS "PD Watt Miru C"
#define USBD_SERIALNUMBER_STRING_FS "2036323055465710002E0026"
#endif
/* Function prototypes */
static void Get_SerialNum(void);
static void IntToUnicode(uint32_t value, uint8_t *pbuf, uint8_t len);

uint8_t *USBD_FS_DeviceDescriptor(USBD_SpeedTypeDef speed, uint16_t *length);
uint8_t *USBD_FS_LangIDStrDescriptor(USBD_SpeedTypeDef speed, uint16_t *length);
uint8_t *USBD_FS_ManufacturerStrDescriptor(USBD_SpeedTypeDef speed,
                                           uint16_t *length);
uint8_t *USBD_FS_ProductStrDescriptor(USBD_SpeedTypeDef speed,
                                      uint16_t *length);
uint8_t *USBD_FS_SerialStrDescriptor(USBD_SpeedTypeDef speed, uint16_t *length);
uint8_t *USBD_FS_ConfigStrDescriptor(USBD_SpeedTypeDef speed, uint16_t *length);
uint8_t *USBD_FS_InterfaceStrDescriptor(USBD_SpeedTypeDef speed,
                                        uint16_t *length);

/* USER CODE BEGIN PFP */
/* Additional string descriptors to fill indices 5 and 6 */
uint8_t *USBD_FS_DummyStr5Descriptor(USBD_SpeedTypeDef speed, uint16_t *length);
uint8_t *USBD_FS_SerialStr6Descriptor(USBD_SpeedTypeDef speed,
                                      uint16_t *length);

#if (USBD_LPM_ENABLED == 1)
uint8_t *USBD_FS_BOSDescriptor(USBD_SpeedTypeDef speed, uint16_t *length);
#endif
/* USER CODE END PFP */

/* Descriptor structure - UPDATED to support indices up to 6 */
USBD_DescriptorsTypeDef FS_Desc = {
    USBD_FS_DeviceDescriptor,          // Device descriptor
    USBD_FS_LangIDStrDescriptor,       // LangID
    USBD_FS_ManufacturerStrDescriptor, // Index 1: Manufacturer
    USBD_FS_ProductStrDescriptor,      // Index 2: Product
    USBD_FS_ConfigStrDescriptor,       // Index 3: Configuration "1.02"
    USBD_FS_InterfaceStrDescriptor,    // Index 4: Interface "PD Watt Miru C"
    USBD_FS_DummyStr5Descriptor,       // Index 5: Placeholder
    USBD_FS_SerialStr6Descriptor,      // Index 6: Serial number
#if (USBD_LPM_ENABLED == 1)
    USBD_FS_BOSDescriptor,
#endif
};

#if defined(__ICCARM__)
#pragma data_alignment = 4
#endif

/* USB standard device descriptor */
__ALIGN_BEGIN uint8_t USBD_FS_DeviceDesc[USB_LEN_DEV_DESC] __ALIGN_END = {
    0x12,                 /* bLength */
    USB_DESC_TYPE_DEVICE, /* bDescriptorType */
    0x00,
    0x02,             /* bcdUSB 2.00 */
    0x00,             /* bDeviceClass */
    0x00,             /* bDeviceSubClass */
    0x00,             /* bDeviceProtocol */
    USB_MAX_EP0_SIZE, /* bMaxPacketSize */
    LOBYTE(USBD_VID), /* idVendor */
    HIBYTE(USBD_VID),
    LOBYTE(USBD_PID_FS), /* idProduct */
    HIBYTE(USBD_PID_FS),
    0x00,
    0x01,                      /* bcdDevice 1.00 */
    USBD_IDX_MFC_STR,          /* Index 1: manufacturer */
    USBD_IDX_PRODUCT_STR,      /* Index 2: product */
    0x06,                      /* Index 6: serial number */
    USBD_MAX_NUM_CONFIGURATION /* bNumConfigurations */
};

#if defined(__ICCARM__)
#pragma data_alignment = 4
#endif

/* USB lang identifier descriptor */
__ALIGN_BEGIN uint8_t USBD_LangIDDesc[USB_LEN_LANGID_STR_DESC] __ALIGN_END = {
    USB_LEN_LANGID_STR_DESC, USB_DESC_TYPE_STRING, LOBYTE(USBD_LANGID_STRING),
    HIBYTE(USBD_LANGID_STRING)};

#if defined(__ICCARM__)
#pragma data_alignment = 4
#endif

/* Internal string descriptor buffer */
__ALIGN_BEGIN uint8_t USBD_StrDesc[USBD_MAX_STR_DESC_SIZ] __ALIGN_END;

/* USER CODE BEGIN StringSerial */
#if (USBD_LPM_ENABLED == 1)
__ALIGN_BEGIN static uint8_t USBD_FS_BOSDesc[USB_SIZ_BOS_DESC] __ALIGN_END = {
    0x05,              /* bLength: BOS Header size */
    USB_DESC_TYPE_BOS, /* bDescriptorType: BOS */
    LOBYTE(USB_SIZ_BOS_DESC), HIBYTE(USB_SIZ_BOS_DESC),
    0x01, /* bNumDeviceCaps */

    /* WebUSB Platform Capability Descriptor */
    0x18, /* bLength */
    0x10, /* bDescriptorType: Device Capability */
    0x05, /* bDevCapabilityType: Platform */
    0x00, /* bReserved */

    /* WebUSB UUID */
    0x38, 0xB6, 0x08, 0x34, 0xA9, 0x09, 0xA0, 0x47, 0x8B, 0xFD, 0xA0, 0x76,
    0x88, 0x15, 0xB6, 0x65,

    0x00, 0x01, /* bcdVersion: 1.00 */
    0x01,       /* bVendorCode */
    0x01        /* iLandingPage */
};
#endif
/* USER CODE END StringSerial */

/**
 * @brief  Return the device descriptor
 */
uint8_t *USBD_FS_DeviceDescriptor(USBD_SpeedTypeDef speed, uint16_t *length) {
  UNUSED(speed);
  *length = sizeof(USBD_FS_DeviceDesc);
  return USBD_FS_DeviceDesc;
}

/**
 * @brief  Return the LangID string descriptor
 */
uint8_t *USBD_FS_LangIDStrDescriptor(USBD_SpeedTypeDef speed,
                                     uint16_t *length) {
  UNUSED(speed);
  *length = sizeof(USBD_LangIDDesc);
  return USBD_LangIDDesc;
}

/**
 * @brief  Return the product string descriptor
 */
uint8_t *USBD_FS_ProductStrDescriptor(USBD_SpeedTypeDef speed,
                                      uint16_t *length) {
  UNUSED(speed);
  USBD_GetString((uint8_t *)USBD_PRODUCT_STRING_FS, USBD_StrDesc, length);
  return USBD_StrDesc;
}

/**
 * @brief  Return the manufacturer string descriptor
 */
uint8_t *USBD_FS_ManufacturerStrDescriptor(USBD_SpeedTypeDef speed,
                                           uint16_t *length) {
  UNUSED(speed);
  USBD_GetString((uint8_t *)USBD_MANUFACTURER_STRING, USBD_StrDesc, length);
  return USBD_StrDesc;
}

/**
 * @brief  Return the serial number string descriptor (Index 3 - NOT USED in
 * device descriptor) This function exists for compatibility but device uses
 * index 6
 */
uint8_t *USBD_FS_SerialStrDescriptor(USBD_SpeedTypeDef speed,
                                     uint16_t *length) {
  UNUSED(speed);
  USBD_GetString((uint8_t *)USBD_SERIALNUMBER_STRING_FS, USBD_StrDesc, length);
  return USBD_StrDesc;
}

/**
 * @brief  Return the configuration string descriptor (Index 3)
 */
uint8_t *USBD_FS_ConfigStrDescriptor(USBD_SpeedTypeDef speed,
                                     uint16_t *length) {
  UNUSED(speed);
  USBD_GetString((uint8_t *)USBD_CONFIGURATION_STRING_FS, USBD_StrDesc, length);
  return USBD_StrDesc;
}

/**
 * @brief  Return the interface string descriptor (Index 4)
 */
uint8_t *USBD_FS_InterfaceStrDescriptor(USBD_SpeedTypeDef speed,
                                        uint16_t *length) {
  UNUSED(speed);
  USBD_GetString((uint8_t *)USBD_INTERFACE_STRING_FS, USBD_StrDesc, length);
  return USBD_StrDesc;
}

/* USER CODE BEGIN AdditionalStringDescriptors */
/**
 * @brief  Dummy string descriptor for index 5 (placeholder)
 */
uint8_t *USBD_FS_DummyStr5Descriptor(USBD_SpeedTypeDef speed,
                                     uint16_t *length) {
  UNUSED(speed);
  /* Return empty string or unused */
  static __ALIGN_BEGIN uint8_t USBD_DummyStr[] __ALIGN_END = {
      4,                    /* bLength: 2 bytes header + 1 char * 2 */
      USB_DESC_TYPE_STRING, /* bDescriptorType */
      ' ', 0                /* Space character in Unicode */
  };
  *length = sizeof(USBD_DummyStr);
  return USBD_DummyStr;
}

/**
 * @brief  Return the serial number string descriptor (Index 6 - USED)
 */
uint8_t *USBD_FS_SerialStr6Descriptor(USBD_SpeedTypeDef speed,
                                      uint16_t *length) {
  UNUSED(speed);
  USBD_GetString((uint8_t *)USBD_SERIALNUMBER_STRING_FS, USBD_StrDesc, length);
  return USBD_StrDesc;
}

#if (USBD_LPM_ENABLED == 1)
/**
 * @brief  Return the BOS descriptor
 */
uint8_t *USBD_FS_BOSDescriptor(USBD_SpeedTypeDef speed, uint16_t *length) {
  UNUSED(speed);
  *length = sizeof(USBD_FS_BOSDesc);
  return (uint8_t *)USBD_FS_BOSDesc;
}
#endif
/* USER CODE END AdditionalStringDescriptors */

/**
 * @brief  Create the serial number string descriptor
 */
static void Get_SerialNum(void) {
  /* Not used - Miru C uses fixed serial number */
}

/**
 * @brief  Convert Hex 32Bits value into char
 */
static void IntToUnicode(uint32_t value, uint8_t *pbuf, uint8_t len) {
  uint8_t idx = 0;

  for (idx = 0; idx < len; idx++) {
    if (((value >> 28)) < 0xA) {
      pbuf[2 * idx] = (value >> 28) + '0';
    } else {
      pbuf[2 * idx] = (value >> 28) + 'A' - 10;
    }

    value = value << 4;
    pbuf[2 * idx + 1] = 0;
  }
}
