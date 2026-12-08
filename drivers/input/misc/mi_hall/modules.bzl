def register_modules(registry):
    registry.register(
        name = "drivers/input/misc/mi_hall/xiaomi_hall",
        out = "xiaomi_hall.ko",
        config = "CONFIG_XIAOMI_HALL_KEY",
        srcs = [
            # do not sort
            "drivers/input/misc/mi_hall/hall_key.c",
        ],
    )
