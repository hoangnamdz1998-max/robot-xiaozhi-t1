#ifndef _VL53L0X_H_
#define _VL53L0X_H_

#ifdef __cplusplus
extern "C" {
#endif

#include "driver/i2c_master.h"

// Initialize sensor on given i2c device handle (bLongRange = 0 or 1)
int vl53l0x_init(i2c_master_dev_handle_t dev, int bLongRange);

// Read current distance in mm (returns -1 on timeout or out of range)
int vl53l0x_read_distance(void);

// Read model and revision
int vl53l0x_get_model(int *model, int *revision);

#ifdef __cplusplus
}
#endif

#endif // _VL53L0X_H_
