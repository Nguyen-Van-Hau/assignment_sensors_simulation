#ifndef __SENSOR_IOCTL_H__
#define __SENSOR_IOCTL_H__

#include <linux/ioctl.h>

#define SENSOR_TYPE_TEMPERATURE 0
#define SENSOR_TYPE_HUMIDITY    1
#define SENSOR_TYPE_PRESSURE    2
#define SENSOR_COUNT            3

#define SENSOR_MAGIC 'S'
#define SENSOR_SELECT       _IOW(SENSOR_MAGIC, 1, int)
#define SENSOR_READ_SAMPLE  _IOR(SENSOR_MAGIC, 2, struct sensor_sample)
#define SENSOR_SET_RATE     _IOW(SENSOR_MAGIC, 3, int)
#define SENSOR_GET_STATS    _IOWR(SENSOR_MAGIC, 4, struct sensor_stats)
#define SENSOR_RESET        _IO(SENSOR_MAGIC, 5)

struct sensor_sample {
    int sensor_id;
    int32_t value;
    int64_t timestamp_us;
};

struct sensor_stats {
    int sensor_id;
    uint32_t read_count;
    uint32_t error_count;
    uint32_t sampling_rate;
    int32_t last_value;
};

#endif /* __SENSOR_IOCTL_H__ */