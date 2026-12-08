load(":drivers/input/keyboard/xiaomi_keyboard_driver/modules.bzl", register_xiaomi_keyboard_driver = "register_modules")
load(":drivers/input/keyboard/xiaomi_qmi_client_kernel/modules.bzl", register_xiaomi_qmi_client_kernel = "register_modules")

def register_modules(registry):
    register_xiaomi_keyboard_driver(registry)
    register_xiaomi_qmi_client_kernel(registry)
