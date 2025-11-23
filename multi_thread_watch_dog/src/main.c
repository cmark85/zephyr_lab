#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/watchdog.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(rt_demo, LOG_LEVEL_INF);

/* Devicetree handles */
#define LED_NODE DT_ALIAS(led0)
#define BTN_NODE DT_ALIAS(sw0)
BUILD_ASSERT(DT_NODE_HAS_STATUS(LED_NODE, okay), "led0 alias not found");
BUILD_ASSERT(DT_NODE_HAS_STATUS(BTN_NODE, okay), "sw0 alias not found");

static const struct gpio_dt_spec led = GPIO_DT_SPEC_GET(LED_NODE, gpios);
static const struct gpio_dt_spec btn = GPIO_DT_SPEC_GET(BTN_NODE, gpios);

/* 中斷回呼用 */
static struct gpio_callback btn_cb;
static struct k_sem btn_sem;  /* ISR 喚醒 worker thread */

/* 固定區塊配置（無碎片） */
/* 	•   建立一個名字叫 slab 的 slab pool
	•	每個 block 大小：32 bytes (SLAB_BLK_SZ)
	•	總共 8 個 block (SLAB_BLK_CNT)
	•	對齊參數 = 4：確保每塊記憶體的起始位址是 4-byte 對齊（對 ARM CPU 來說，字對齊比較快）
*/
#define SLAB_BLK_SZ   32
#define SLAB_BLK_CNT  8
K_MEM_SLAB_DEFINE(slab, SLAB_BLK_SZ, SLAB_BLK_CNT, 4);

/* threads */
K_THREAD_STACK_DEFINE(led_stack, 1024);
struct k_thread led_thread;

K_THREAD_STACK_DEFINE(log_stack, 1024);
struct k_thread log_thread;

/* 看門狗*/
static const struct device *wdt;
static int wdt_ch = -1;

static int setup_watchdog(void)
{
    const struct device *dev = DEVICE_DT_GET(DT_NODELABEL(iwdg));
    if (!device_is_ready(dev)) {
        LOG_WRN("IWDG not ready; watchdog disabled");
        return -ENODEV;
    }

    struct wdt_timeout_cfg cfg = {
        .window.min = 0,
        .window.max = 8000,             /* 8 秒 */
        .flags = WDT_FLAG_RESET_SOC,
        .callback = NULL,
    };

    int ch = wdt_install_timeout(dev, &cfg);
    if (ch < 0) {
        /* -ENOMEM/-EBUSY 常見於 IWDG 已在跑（上次配置還在生效） */
        LOG_WRN("wdt_install_timeout failed: %d (likely already running)", ch);
        /* 放棄使用看門狗（避免陷入迴圈） */
        return 0;
    }
    
    wdt_ch = ch;

    /* 立刻 setup 並先餵一次，避免早期逾時 */
    int ret = wdt_setup(dev, 0);
    if (ret && ret != -EALREADY) {
        LOG_WRN("wdt_setup failed: %d", ret);
        return ret;
    }

    if (wdt_ch >= 0) {
        wdt_feed(dev, wdt_ch);
    }

    /* 把全域 device 保存下來供後續餵狗 */
    wdt = dev;
    return 0;
}

/* GPIO 中斷回呼（用驅動提供的 callback 機制即可） */
static void btn_isr(const struct device *port, struct gpio_callback *cb, uint32_t pins)
{
    // ARG_UNUSED 消除「變數未使用」的編譯警告。
    ARG_UNUSED(port);
    ARG_UNUSED(cb);
    ARG_UNUSED(pins);
    k_sem_give(&btn_sem);
}

/* 亮燈執行緒：反應外部事件 */
static void led_thread_fn(void *a, void *b, void *c)
{
    ARG_UNUSED(a); ARG_UNUSED(b); ARG_UNUSED(c);
    bool on = false;

    while (1) {
        k_sem_take(&btn_sem, K_FOREVER);
        on = !on;
        gpio_pin_set_dt(&led, on);

        /* 使用 slab 模擬事件快取（固定 32B ) (非必要步驟僅練習)*/
        void *buf = NULL;
        if (k_mem_slab_alloc(&slab, &buf, K_NO_WAIT) == 0) {
            memset(buf, 0xA5, SLAB_BLK_SZ);
            k_mem_slab_free(&slab, &buf);
        }

        /* 喚狗，確保系統仍在跑（若啟用） */
        /*  wdt_ch >= 0 的「channel」是什麼？
        	•	有些硬體/驅動支援多個「逾時通道」（multi-timeout）。
	        •	wdt_install_timeout() 會回傳一個 channel id，你之後用 wdt_feed(wdt, channel_id) 餵指定通道。
	        •	多通道可以服務不同次系統，逾時動作可能不同（視驅動）。
        */
        if (wdt && wdt_ch >= 0) {
            wdt_feed(wdt, wdt_ch);
        }
    }
}

/* 記錄執行緒：較低優先，模擬背景工作 */
/* 模擬一個較低優先、週期性背景任務（印 log、觀察堆疊剩餘量等）。 */
static void log_thread_fn(void *a, void *b, void *c)
{
    ARG_UNUSED(a); ARG_UNUSED(b); ARG_UNUSED(c);
    
    while (1) {
        size_t rem = 0;
        k_thread_stack_space_get(k_current_get(), &rem); /* 在開發期監看目前 thread 的剩餘 stack，幫你估算是否夠用（避免 overflow）。 */
        LOG_INF("tick: uptime=%u ms, stack rem=%u B",
                (uint32_t)k_uptime_get(), (unsigned)rem);
        k_sleep(K_MSEC(200)); /* 避免狂刷 log、也讓出 CPU 給其他較高優先 thread（或 idle）。 */
    }
}

int main(void)
{
    LOG_INF("System booted! uptime=%u", (uint32_t)k_uptime_get());
    /* Watchdog（選配） */
    setup_watchdog();
    
    /* GPIO init */
    if (!device_is_ready(led.port) || !device_is_ready(btn.port)) {
        LOG_ERR("GPIO dev not ready");
        return 0;
    }
    gpio_pin_configure_dt(&led, GPIO_OUTPUT_INACTIVE);

    /* B1（PC13）是低有效 → 預設上拉；按下是 0（ACTIVE） */
    gpio_pin_configure_dt(&btn, GPIO_INPUT | GPIO_PULL_UP);
    gpio_pin_interrupt_configure_dt(&btn, GPIO_INT_EDGE_TO_ACTIVE); /* falling edge: 1->0：按下觸發 */

    gpio_init_callback(&btn_cb, btn_isr, BIT(btn.pin));
    gpio_add_callback(btn.port, &btn_cb);

    /* 同步物件 */
    k_sem_init(&btn_sem, 0, 1);


    /* 建兩個執行緒（不同優先） */
    /*
        k_thread_create() 的「schedule delay」是什麼？
	    •	最後一個參數 delay（k_timeout_t），例如 K_NO_WAIT、K_MSEC(10)。代表這個 thread 什麼時候變成可排程（ready）。
	    •	K_NO_WAIT：馬上加入排程。
	    •	K_MSEC(10)：延遲 10ms 才開始進入 ready 狀態。
    */
    k_thread_create(&led_thread, led_stack, K_THREAD_STACK_SIZEOF(led_stack),
                    led_thread_fn, NULL, NULL, NULL,
                    K_PRIO_PREEMPT(1), 0, K_NO_WAIT);   /* 高優先 */

    k_thread_create(&log_thread, log_stack, K_THREAD_STACK_SIZEOF(log_stack),
                    log_thread_fn, NULL, NULL, NULL,
                    K_PRIO_PREEMPT(3), 0, K_MSEC(10));  /* 低優先，延遲啟動 */

    LOG_INF("RT demo ready. Press B1 to toggle LED.");
    return 0;
}