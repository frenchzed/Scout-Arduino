#pragma once
#include <stdint.h>
#include <stddef.h>
typedef enum { FRAMESIZE_96X96, FRAMESIZE_QQVGA, FRAMESIZE_128X128, FRAMESIZE_QCIF, FRAMESIZE_HQVGA, FRAMESIZE_240X240, FRAMESIZE_QVGA, FRAMESIZE_320X320, FRAMESIZE_CIF } framesize_t;
typedef enum { PIXFORMAT_JPEG, PIXFORMAT_RGB565 } pixformat_t;
typedef struct { framesize_t framesize; uint8_t quality; } camera_status_t;
typedef struct sensor { pixformat_t pixformat; camera_status_t status; int (*set_framesize)(struct sensor*, framesize_t); int (*set_quality)(struct sensor*, int); } sensor_t;
typedef struct { uint8_t *buf; size_t len; pixformat_t format; } camera_fb_t;
sensor_t *esp_camera_sensor_get();
camera_fb_t *esp_camera_fb_get(); void esp_camera_fb_return(camera_fb_t*);
bool frame2jpg_cb(camera_fb_t*, int, size_t(*)(void*,size_t,const void*,size_t), void*);
bool frame2jpg(camera_fb_t*, int, uint8_t**, size_t*);
