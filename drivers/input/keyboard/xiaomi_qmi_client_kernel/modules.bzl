def register_modules(registry):
    registry.register(
        name = "drivers/input/keyboard/xiaomi_qmi_client_kernel/xiaomi_qmi_client_kernel_shuntian",
        out = "xiaomi_qmi_client_kernel_shuntian.ko",
        config = "CONFIG_XIAOMI_QMI_CLIENT_KERNEL_SHUNTIAN",
        srcs = [
            "drivers/input/keyboard/xiaomi_qmi_client_kernel/xiaomi_qmi_client.c",
        ],
        deps = [
            "drivers/soc/qcom/qmi_helpers",
        ],
    )
