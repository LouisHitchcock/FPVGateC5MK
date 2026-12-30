// Two start-up faults of the ESP32-C5 rev 1.0 (IDF 5.5.1), worked around by
// wrapping the IDF functions that lead into them (--wrap in CMakeLists.txt).
// Both run before app_main, so everything here stays in RAM and prints nothing.
#include "esp_attr.h"
#include "esp_rom_sys.h"
#include "hal/clk_tree_ll.h"
#include "soc/pcr_struct.h"

extern "C" {
void __real_esp_rtc_init(void);
void __real_esp_perip_clk_init(void);

// After any reset except a software one, the bootloader hands over with the CPU
// at 80 MHz, divided down from the 240 MHz PLL. Code fetched from flash in that
// state can arrive shifted by a few bits. Depending on where the linker put the
// start-up code, that is an illegal instruction on each such boot and then a
// restart. Run from the crystal, as after a software reset, until esp_clk_init()
// selects 240 MHz. esp_rtc_init() is the first start-up function in flash.
void IRAM_ATTR __wrap_esp_rtc_init(void) {
    clk_ll_cpu_set_divider(1);
    clk_ll_ahb_set_divider(1);
    clk_ll_cpu_set_src(SOC_CPU_CLK_SRC_XTAL);
    clk_ll_bus_update();
    esp_rom_set_cpu_ticks_per_us(clk_ll_xtal_get_freq_mhz());
    __real_esp_rtc_init();
}

// IDF stops the UART0 clock when the console is not on UART0. The ROM then hangs
// at the next reset over USB, out of reach of esptool, until the board is
// replugged with BOOT held (espressif/esp-idf issue 18089).
void IRAM_ATTR __wrap_esp_perip_clk_init(void) {
    __real_esp_perip_clk_init();
    PCR.uart0_conf.uart0_clk_en = 1;
    PCR.uart0_sclk_conf.uart0_sclk_en = 1;
}
}
