idf_component_register(
    SRCS "app_main.c"
         "../../src/novsa_dsp.c"
         "../../src/novsa_sync.c"
         "../../src/nokelvin_phy.c"
         "../../src/nokelvin_cal.c"
    INCLUDE_DIRS "." "../../include"
    REQUIRES esp_sdr nvs_flash app_update esp_partition esp_timer esp_driver_tsens
)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Werror)
