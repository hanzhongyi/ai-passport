idf_component_register(
    SRCS "app_main.c"
         "idea_recorder.c"
         "idea_store.c"
    INCLUDE_DIRS "."
    REQUIRES bsp spiffs spi_flash
)
