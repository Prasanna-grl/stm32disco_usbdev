#ifndef __USBD_DESC__C__
#define __USBD_DESC__C__

#ifdef __cplusplus
extern "C" {
#endif

#include "usbd_def.h"

#define DEVICE_ID1 (UID_BASE)
#define DEVICE_ID2 (UID_BASE + 0x4)
#define DEVICE_ID3 (UID_BASE + 0x8)
#define USB_SIZ_STRING_SERIAL 0x1A

/* USER CODE BEGIN EXPORTED_VARIABLES */
extern USBD_DescriptorsTypeDef FS_Desc;

/* Additional string descriptor functions */
extern uint8_t *USBD_FS_DummyStr5Descriptor(USBD_SpeedTypeDef speed,
                                            uint16_t *length);
extern uint8_t *USBD_FS_SerialStr6Descriptor(USBD_SpeedTypeDef speed,
                                             uint16_t *length);
/* USER CODE END EXPORTED_VARIABLES */

#ifdef __cplusplus
}
#endif

#endif /* __USBD_DESC__C__ */
