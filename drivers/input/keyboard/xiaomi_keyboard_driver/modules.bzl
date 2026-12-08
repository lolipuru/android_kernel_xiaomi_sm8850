def register_modules(registry):
    registry.register(
        name = "drivers/input/keyboard/xiaomi_keyboard_driver/xiaomi_keyboard_driver_shuntian",
        out = "xiaomi_keyboard_driver_shuntian.ko",
        config = "CONFIG_KEYBOARD_XIAOMI_SHUNTIAN",
        srcs = [
            # do not sort
            "drivers/input/keyboard/xiaomi_keyboard_driver/xiaomi_keyboard.c",
            "drivers/input/keyboard/xiaomi_keyboard_driver/xiaomi_keyboard.h",
            "drivers/input/keyboard/xiaomi_keyboard_driver/xiaomi_keyboard_evdev.c",
            "drivers/input/keyboard/xiaomi_keyboard_driver/xiaomi_keyboard_evdev.h",
            "drivers/input/keyboard/xiaomi_keyboard_driver/xiaomi_keyboard_macro.h",
            "drivers/input/keyboard/xiaomi_keyboard_driver/xiaomi_keypad.c",
            "drivers/input/keyboard/xiaomi_keyboard_driver/xiaomi_keypad.h",
            "drivers/input/keyboard/xiaomi_keyboard_driver/xiaomi_keypad_sysfs.c",
            "drivers/input/keyboard/xiaomi_keyboard_driver/xiaomi_keypad_sysfs.h",
            "drivers/input/keyboard/xiaomi_keyboard_driver/xiaomi_touchpad.c",
            "drivers/input/keyboard/xiaomi_keyboard_driver/xiaomi_touchpad.h",
            "drivers/input/keyboard/xiaomi_keyboard_driver/xiaomi_touchpad_sysfs.c",
            "drivers/input/keyboard/xiaomi_keyboard_driver/xiaomi_touchpad_sysfs.h",
        ],
    )
