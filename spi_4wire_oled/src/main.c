#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/display.h>
#include <zephyr/logging/log.h>
#include <string.h> 

LOG_MODULE_REGISTER(my_oled_app, LOG_LEVEL_INF);

const struct device *display_dev = DEVICE_DT_GET(DT_NODELABEL(ssd1306));


#define SCREEN_WIDTH 128
#define SCREEN_HEIGHT 64
#define BUFFER_SIZE (SCREEN_WIDTH * SCREEN_HEIGHT / 8) 

static uint8_t buf[BUFFER_SIZE];

int main(void)
{
    LOG_INF("Starting OLED SPI Signal Test...");

    if (!device_is_ready(display_dev)) {
        LOG_ERR("Device %s is not ready", display_dev->name);
        return 0;
    }
    LOG_INF("Device %s is ready!", display_dev->name);

    display_blanking_off(display_dev);

    struct display_buffer_descriptor desc;
    desc.buf_size = BUFFER_SIZE;
    desc.width = SCREEN_WIDTH;
    desc.height = SCREEN_HEIGHT;
    desc.pitch = SCREEN_WIDTH;

 while (1) {
    
        LOG_INF("Sending 0xAA Pattern...");
        memset(buf, 0xAA, BUFFER_SIZE); 
        display_write(display_dev, 0, 0, &desc, buf);

        k_sleep(K_MSEC(10));

        LOG_INF("Sending 0x55 Pattern...");
        memset(buf, 0x55, BUFFER_SIZE);
        display_write(display_dev, 0, 0, &desc, buf);
        
        k_sleep(K_MSEC(10)); 
    }
    return 0;
}