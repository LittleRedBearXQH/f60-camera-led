// SPDX-License-Identifier: GPL-2.0-only
/* Changxing60 experimental torch adapter, reconstructed from stock ARM64 code.
 * The original binary programs fixed codes 15/31, NOT calibrated mA values.
 * Default mode logs operations only. No writes during probe or auto-loading.
 */
#include <linux/leds.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/regmap.h>
#include <linux/workqueue.h>

static bool allow_hw;
module_param(allow_hw, bool, 0444);
MODULE_PARM_DESC(allow_hw, "Enable PMIC writes; default false (trace only)");
static unsigned int pulse_ms = 100;
module_param(pulse_ms, uint, 0444);
MODULE_PARM_DESC(pulse_ms, "One-shot duration 10..500ms; default 100ms");

struct f60_op { unsigned int reg, mask, value; bool write; };
#include "stock_sequences.h"

struct f60_saved { unsigned int reg, mask, value; };
struct f60_torch {
    struct device *dev;
    struct regmap *map;
    struct led_classdev led;
    struct mutex lock;
    struct delayed_work off_work;
    struct f60_saved saved[24];
    unsigned int nsaved;
    bool active, stopping;
};

static int f60_apply(struct f60_torch *t, const struct f60_op *ops,
                     size_t n, bool finish)
{
    int first = 0, ret;
    size_t i;
    for (i = 0; i < n; i++) {
        if (!allow_hw) {
            dev_info(t->dev, "dry-run %s reg=%#x mask=%#x value=%#x\n",
                     ops[i].write ? "write" : "update",
                     ops[i].reg, ops[i].mask, ops[i].value);
            continue;
        }
        ret = ops[i].write ? regmap_write(t->map, ops[i].reg, ops[i].value) :
            regmap_update_bits(t->map, ops[i].reg, ops[i].mask, ops[i].value);
        if (ret && !first)
            first = ret;
        if (ret && !finish)
            break;
    }
    return first;
}

static int f60_collect(struct f60_torch *t, const struct f60_op *ops, size_t n)
{
    unsigned int i, j;
    for (i = 0; i < n; i++) {
        for (j = 0; j < t->nsaved; j++)
            if (t->saved[j].reg == ops[i].reg)
                break;
        if (j == t->nsaved) {
            if (j == ARRAY_SIZE(t->saved))
                return -E2BIG;
            t->saved[j].reg = ops[i].reg;
            t->saved[j].mask = 0;
            t->nsaved++;
        }
        t->saved[j].mask |= ops[i].mask;
    }
    return 0;
}

static int f60_snapshot(struct f60_torch *t)
{
    unsigned int i;
    int ret;
    if (!allow_hw)
        return 0;
    t->nsaved = 0;
#define COLLECT(name) do { \
    ret = f60_collect(t, name, ARRAY_SIZE(name)); \
    if (ret) goto fail; \
} while (0)
    COLLECT(stock_probe);
    COLLECT(stock_cfg_value_torch);
    COLLECT(stock_open_torch);
    COLLECT(stock_close_torch);
#undef COLLECT
    for (i = 0; i < t->nsaved; i++) {
        ret = regmap_read(t->map, t->saved[i].reg, &t->saved[i].value);
        if (ret)
            goto fail;
    }
    return 0;
fail:
    t->nsaved = 0; /* No writes have occurred, so no partial restore. */
    return ret;
}

static int f60_restore(struct f60_torch *t)
{
    int first = 0, ret;
    unsigned int i;
    if (!allow_hw)
        return 0;
    /* Restore data registers first, and parent clock/power bits last. */
    for (i = t->nsaved; i > 0; i--) {
        struct f60_saved *s = &t->saved[i-1];
        ret = regmap_update_bits(t->map, s->reg, s->mask, s->value);
        if (ret && !first)
            first = ret;
    }
    if (!first)
        t->nsaved = 0;
    return first;
}

static int f60_off_locked(struct f60_torch *t)
{
    int ret = 0, restore;
    if (t->active || t->nsaved) {
        ret = f60_apply(t, stock_close_torch, ARRAY_SIZE(stock_close_torch), true);
        restore = f60_restore(t);
        if (!ret)
            ret = restore;
        t->active = false;
    }
    WRITE_ONCE(t->led.brightness, LED_OFF);
    if (ret)
        dev_err(t->dev, "off/restore failed: %d\n", ret);
    return ret;
}

static void f60_timeout(struct work_struct *work)
{
    struct f60_torch *t = container_of(to_delayed_work(work), struct f60_torch, off_work);
    mutex_lock(&t->lock);
    f60_off_locked(t);
    mutex_unlock(&t->lock);
}

static int f60_brightness(struct led_classdev *led, enum led_brightness value)
{
    struct f60_torch *t = container_of(led, struct f60_torch, led);
    int ret;
    cancel_delayed_work_sync(&t->off_work);
    mutex_lock(&t->lock);
    ret = f60_off_locked(t);
    if (!value || ret)
        goto out;
    if (t->stopping) {
        ret = -ESHUTDOWN;
        goto out;
    }
    ret = f60_snapshot(t);
    if (ret)
        goto out;
    t->active = true; /* Enables rollback if a later operation fails. */
#define APPLY(name) do { \
    ret = f60_apply(t, name, ARRAY_SIZE(name), false); \
    if (ret) goto rollback; \
} while (0)
    APPLY(stock_probe);
    APPLY(stock_cfg_value_torch);
    APPLY(stock_open_torch);
#undef APPLY
    WRITE_ONCE(led->brightness, 1);
    schedule_delayed_work(&t->off_work, msecs_to_jiffies(pulse_ms));
    goto out;
rollback:
    f60_off_locked(t);
out:
    mutex_unlock(&t->lock);
    return ret;
}

static int f60_probe(struct platform_device *pdev)
{
    struct f60_torch *t;
    u32 regs[2];
    int ret;
    if (pulse_ms < 10 || pulse_ms > 500)
        return -EINVAL;
    ret = of_property_read_u32_array(pdev->dev.of_node, "reg", regs, 2);
    if (ret || regs[0] != 0x2388 || regs[1] != 0x238c)
        return dev_err_probe(&pdev->dev, -EINVAL, "Unexpected board register binding\n");
    t = devm_kzalloc(&pdev->dev, sizeof(*t), GFP_KERNEL);
    if (!t)
        return -ENOMEM;
    t->dev = &pdev->dev;
    if (allow_hw) {
        t->map = dev_get_regmap(pdev->dev.parent, NULL);
        if (!t->map)
            return -EPROBE_DEFER;
    }
    mutex_init(&t->lock);
    INIT_DELAYED_WORK(&t->off_work, f60_timeout);
    t->led.name = "f60:white:torch";
    t->led.max_brightness = 1;
    t->led.brightness_set_blocking = f60_brightness;
    platform_set_drvdata(pdev, t);
    ret = devm_led_classdev_register(&pdev->dev, &t->led);
    if (!ret)
        dev_info(&pdev->dev, "%s, pulse=%ums, original fixed current codes 15/31\n",
                 allow_hw ? "hardware writes enabled" : "trace-only mode", pulse_ms);
    return ret;
}

static void f60_stop(struct platform_device *pdev)
{
    struct f60_torch *t = platform_get_drvdata(pdev);
    cancel_delayed_work_sync(&t->off_work);
    mutex_lock(&t->lock);
    t->stopping = true;
    f60_off_locked(t);
    mutex_unlock(&t->lock);
}

static int f60_suspend(struct device *dev)
{
    struct f60_torch *t = dev_get_drvdata(dev);
    int ret;
    cancel_delayed_work_sync(&t->off_work);
    mutex_lock(&t->lock);
    ret = f60_off_locked(t);
    mutex_unlock(&t->lock);
    return ret;
}
static DEFINE_SIMPLE_DEV_PM_OPS(f60_pm, f60_suspend, NULL);
static const struct of_device_id f60_of_match[] = {
    { .compatible = "sprd,ump9620-keypad-led-flash" },
    { }
};
MODULE_DEVICE_TABLE(of, f60_of_match);
static struct platform_driver f60_driver = {
    .probe = f60_probe,
    .remove = f60_stop,
    .shutdown = f60_stop,
    .driver = { .name = "f60-ump9620-torch", .of_match_table = f60_of_match,
                .pm = pm_sleep_ptr(&f60_pm) },
};
module_platform_driver(f60_driver);
MODULE_DESCRIPTION("Changxing60 UMP9620 stock-sequence experimental one-shot torch");
MODULE_LICENSE("GPL");
