idf_component_register(SRCS "main.c"
                       INCLUDE_DIRS ".")

# Pack ../spiffs into the "storage" SPIFFS partition on every build.
spiffs_create_partition_image(storage "${CMAKE_CURRENT_LIST_DIR}/../spiffs" FLASH_IN_PROJECT)
