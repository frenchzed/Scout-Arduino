#pragma once
#include <stdint.h>
#include <stddef.h>
typedef enum { FRAMESIZE_96X96, FRAMESIZE_QQVGA, FRAMESIZE_128X128, FRAMESIZE_QCIF, FRAMESIZE_HQVGA, FRAMESIZE_240X240, FRAMESIZE_QVGA, FRAMESIZE_320X320, FRAMESIZE_CIF } framesize_t;
typedef enum { PIXFORMAT_JPEG, PIXFORMAT_RGB565 } pixformat_t;
typedef struct { framesize_t framesize; uint8_t quality; int8_t brightness, contrast, saturation; uint8_t hmirror, vflip; } camera_status_t;
typedef struct sensor { pixformat_t pixformat; camera_status_t status; int (*set_framesize)(struct sensor*, framesize_t); int (*set_quality)(struct sensor*, int);
  int (*set_brightness)(struct sensor*, int); int (*set_contrast)(struct sensor*, int); int (*set_saturation)(struct sensor*, int);
  int (*set_hmirror)(struct sensor*, int); int (*set_vflip)(struct sensor*, int); } sensor_t;
#include <sys/time.h>
typedef struct { uint8_t *buf; size_t len; pixformat_t format; struct timeval timestamp; } camera_fb_t;
sensor_t *esp_camera_sensor_get();
camera_fb_t *esp_camera_fb_get(); void esp_camera_fb_return(camera_fb_t*);
