load(":drivers/input/keyboard/xiaomi_keyboard_driver/modules.bzl", register_xiaomi_keyboard_driver = "register_modules")

def register_modules(registry):
    register_xiaomi_keyboard_driver(registry)
