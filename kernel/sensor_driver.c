#include <linux/init.h>
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/fs.h>
#include <linux/uaccess.h>
#include <linux/random.h>
#include <linux/timekeeping.h>
#include <linux/spinlock.h>
#include <linux/miscdevice.h>
#include <linux/stat.h>
#include "sensor_ioctl.h"

#define RING_SIZE           8
#define TEMP_MIN            2000
#define TEMP_MAX            8000
#define HUMI_MIN            1000
#define HUMI_MAX            9500
#define PRESS_MIN           90000
#define PRESS_MAX           110000
#define SAMPLING_RATE_MIN   1
#define SAMPLING_RATE_MAX   100

struct sensor_ring_buffer {
    int32_t data[RING_SIZE];
    int head;
    int tail;
    int count;
    spinlock_t lock;
};

struct my_sensor {
    struct sensor_stats stat;
    struct sensor_ring_buffer ring;
    struct hrtimer timer;
    wait_queue_head_t wait_queue;
    spinlock_t lock;
};

struct sensor_private_data {
    int sensor_id;
};

static struct my_sensor my_sensors[SENSOR_COUNT];

static enum hrtimer_restart sensor_update_value(struct hrtimer *timer)
{
    unsigned long flags;
    int32_t new_value;
    ktime_t sampling_period;
    uint32_t current_rate;
    bool buffer_overflow = false;

    struct my_sensor *sensor = container_of(timer, struct my_sensor, timer);

    if (sensor->stat.sensor_id == SENSOR_TYPE_TEMPERATURE) {
        new_value = TEMP_MIN + (int32_t)(get_random_u32() % (TEMP_MAX - TEMP_MIN + 1));  
    } else if (sensor->stat.sensor_id == SENSOR_TYPE_HUMIDITY) {
        new_value = HUMI_MIN + (int32_t)(get_random_u32() % (HUMI_MAX - HUMI_MIN + 1));  
    } else if (sensor->stat.sensor_id == SENSOR_TYPE_PRESSURE) {
        new_value = PRESS_MIN + (int32_t)(get_random_u32() % (PRESS_MAX - PRESS_MIN + 1));  
    } else {
        new_value = 0;
    }

    spin_lock_irqsave(&sensor->ring.lock, flags);
    sensor->ring.data[sensor->ring.head] = new_value;
    sensor->ring.head = (sensor->ring.head + 1) % RING_SIZE;

    if (sensor->ring.count < RING_SIZE) {
        sensor->ring.count++;
    } else {
        sensor->ring.tail = (sensor->ring.tail + 1) % RING_SIZE;
        buffer_overflow = true;
    }
    spin_unlock_irqrestore(&sensor->ring.lock, flags);

    wake_up_interruptible(&sensor->wait_queue);

    spin_lock_irqsave(&sensor->lock, flags);
    sensor->stat.last_value = new_value;
    if (buffer_overflow) {
        sensor->stat.error_count++;
    }
    current_rate = sensor->stat.sampling_rate;
    spin_unlock_irqrestore(&sensor->lock, flags);

    if (current_rate == 0) {
        current_rate = 1;
    }
    
    sampling_period = ms_to_ktime(1000 / current_rate);
    hrtimer_forward_now(timer, sampling_period);

    return HRTIMER_RESTART;
}

static int sensor_open(struct inode *inode, struct file *file)
{
    struct sensor_private_data *priv_data;

    pr_info("sensor open\n");
    priv_data = kzalloc(sizeof(struct sensor_private_data), GFP_KERNEL);
    if (!priv_data) {
        pr_err("Memory allocation for private data failed");
        return -ENOMEM;
    }

    priv_data->sensor_id = 0;
    file->private_data = priv_data;

    pr_info("sensor open done\n");
    return 0;
}

static int sensor_release(struct inode *inode, struct file *file)
{
    struct sensor_private_data *priv_data = file->private_data;

    pr_info("sensor release\n");
    if (priv_data) {
        kfree(priv_data);
    }

    pr_info("sensor release done\n");
    return 0;
}


static ssize_t sensor_read(struct file *file, char __user *buf, size_t count, loff_t *ppos)
{
    unsigned long flags;
    struct sensor_sample sample;
    size_t sample_size = sizeof(struct sensor_sample);
    struct sensor_private_data *priv_data = file->private_data;
    struct my_sensor *sensor;

    if (*ppos > 0) {
        return 0;
    }
    if (count < sample_size) {
        return -EINVAL;
    }

    if (priv_data->sensor_id < 0 || priv_data->sensor_id >= SENSOR_COUNT) {
        return -EFAULT;
    }

    sensor = &my_sensors[priv_data->sensor_id];
    sample.sensor_id = priv_data->sensor_id;

    if (wait_event_interruptible(sensor->wait_queue, sensor->ring.count > 0)) {
        return -ERESTARTSYS;
    }

    spin_lock_irqsave(&sensor->ring.lock, flags);
    sample.value = sensor->ring.data[sensor->ring.tail];
    sensor->ring.tail = (sensor->ring.tail + 1) % RING_SIZE;
    sensor->ring.count--;
    spin_unlock_irqrestore(&sensor->ring.lock, flags);

    spin_lock_irqsave(&sensor->lock, flags);
    sensor->stat.read_count++;
    spin_unlock_irqrestore(&sensor->lock, flags);

    sample.timestamp_us = ktime_get_real_ns() / 1000;
    if (copy_to_user(buf, &sample, sample_size)) {
        return -EFAULT;
    }

    *ppos = sample_size;

    return sample_size;
}

static long sensor_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
    struct sensor_private_data *priv_data = file->private_data;
    int user_value;
    struct sensor_sample sample;
    struct my_sensor *sensor;
    unsigned long flags;
    struct sensor_stats sensor_stat;

    switch (cmd) {
        case SENSOR_SELECT:
            if (copy_from_user(&user_value, (int __user *)arg, sizeof(int))) {
                return -EFAULT;
            }

            if (user_value < 0 || user_value >= SENSOR_COUNT) {
                return -EINVAL;
            }

            priv_data->sensor_id = user_value;
            pr_info("Changed sensor id to %d\n", priv_data->sensor_id);
            break;
        case SENSOR_READ_SAMPLE:
            sensor = &my_sensors[priv_data->sensor_id];
            sample.sensor_id = priv_data->sensor_id;

            if (wait_event_interruptible(sensor->wait_queue, sensor->ring.count > 0)) {
                return -ERESTARTSYS;
            }

            spin_lock_irqsave(&sensor->ring.lock, flags);
            sample.value = sensor->ring.data[sensor->ring.tail];
            sensor->ring.tail = (sensor->ring.tail + 1) % RING_SIZE;
            sensor->ring.count--;
            spin_unlock_irqrestore(&sensor->ring.lock, flags);

            spin_lock_irqsave(&sensor->lock, flags);
            sensor->stat.read_count++;
            spin_unlock_irqrestore(&sensor->lock, flags);

            sample.timestamp_us = ktime_get_real_ns() / 1000;
            if (copy_to_user((void __user *)arg, &sample, sizeof(struct sensor_sample))) {
                return -EFAULT;
            }
            break;
        case SENSOR_SET_RATE:
            if (copy_from_user(&user_value, (int __user *)arg, sizeof(int))) {
                return -EFAULT;
            }

            if (user_value < SAMPLING_RATE_MIN || user_value > SAMPLING_RATE_MAX) {
                return -EINVAL;
            }

            sensor = &my_sensors[priv_data->sensor_id];

            spin_lock_irqsave(&sensor->lock, flags);
            sensor->stat.sampling_rate = (uint32_t)user_value;
            spin_unlock_irqrestore(&sensor->lock, flags);
            pr_info("Changed sampling rate (sensor id: %d) to %d Hz\n", priv_data->sensor_id, sensor->stat.sampling_rate);
            break;
        case SENSOR_GET_STATS:
            if (copy_from_user(&sensor_stat, (struct sensor_stats __user *)arg, sizeof(struct sensor_stats))) {
                return -EFAULT;
            }
            if (sensor_stat.sensor_id < 0 || sensor_stat.sensor_id >= SENSOR_COUNT) {
                return -EINVAL;
            }

            sensor = &my_sensors[sensor_stat.sensor_id];
            spin_lock_irqsave(&sensor->lock, flags);
            sensor_stat = sensor->stat;
            spin_unlock_irqrestore(&sensor->lock, flags);

            if (copy_to_user((void __user *)arg, &sensor_stat, sizeof(struct sensor_stats))) {
                return -EFAULT;
            }
            break;
        case SENSOR_RESET:
            sensor = &my_sensors[priv_data->sensor_id];
            spin_lock_irqsave(&sensor->lock, flags);
            sensor->stat.read_count = 0;
            sensor->stat.error_count = 0;
            // sensor->stat.sampling_rate = 1;
            spin_unlock_irqrestore(&sensor->lock, flags);
            break;

        default:
            /* ENOTTY (Inappropriate ioctl for device) */
            return -ENOTTY;
    }
    return 0;
}

static const struct file_operations sensor_fops = {
    .owner          = THIS_MODULE,
    .open           = sensor_open,
    .release        = sensor_release,
    .read           = sensor_read,
    .unlocked_ioctl = sensor_ioctl,
};

static struct miscdevice sensor_misc = {
    .minor = MISC_DYNAMIC_MINOR,
    .name = "sensor0",
    .fops = &sensor_fops,
    .mode = 0644
};

static int __init sensor_init(void)
{
    int i;
    int ret;

    pr_info("sensor init\n");
    for (i=0; i<SENSOR_COUNT; i++) {
        my_sensors[i].stat.sensor_id = i;
        my_sensors[i].stat.read_count = 0;
        my_sensors[i].stat.error_count = 0;
        my_sensors[i].stat.sampling_rate = 1;
        my_sensors[i].stat.last_value = 0;

        memset(&my_sensors[i].ring, 0, sizeof(struct sensor_ring_buffer));
        spin_lock_init(&my_sensors[i].ring.lock);

        init_waitqueue_head(&my_sensors[i].wait_queue);
        spin_lock_init(&my_sensors[i].lock);

        // hrtimer_init(&my_sensors[i].timer, CLOCK_MONOTONIC, HRTIMER_MODE_REL);
        // my_sensors[i].timer.function = sensor_update_value;
        hrtimer_setup(&my_sensors[i].timer, sensor_update_value, CLOCK_MONOTONIC, HRTIMER_MODE_REL);
        hrtimer_start(&my_sensors[i].timer, ms_to_ktime(1000 / my_sensors[i].stat.sampling_rate), HRTIMER_MODE_REL);
    }

    ret = misc_register(&sensor_misc);
    if (ret) {
        pr_err("Register misc device failed\n");
        for (i=0; i<SENSOR_COUNT; i++) {
            hrtimer_cancel(&my_sensors[i].timer);
        }
        return ret;
    }

    pr_info("sensor init done\n");
    return 0;
}

static void __exit sensor_exit(void)
{
    int i;

    pr_info("sensor exit\n");
    for (i=0; i<SENSOR_COUNT; i++) {
        hrtimer_cancel(&my_sensors[i].timer);
    }

    misc_deregister(&sensor_misc);
    pr_info("sensor exit done\n");
}

module_init(sensor_init);
module_exit(sensor_exit);
MODULE_DESCRIPTION("Sensors simulation driver");
MODULE_AUTHOR("Van Hau");
MODULE_LICENSE("GPL");

