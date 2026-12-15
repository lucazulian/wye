// The smallest program worth deploying to a Raspberry Pi Pico: the LED blinks, and each
// blink is counted on the USB serial port, where Wye's serial monitor shows it.
#include <stdio.h>

#include "pico/stdlib.h"

int main(void) {
    // Standard output over USB. This also makes the board answer the request to restart
    // into its bootloader, which is how it is flashed again without touching BOOTSEL.
    stdio_init_all();
    gpio_init(PICO_DEFAULT_LED_PIN);
    gpio_set_dir(PICO_DEFAULT_LED_PIN, GPIO_OUT);
    for (unsigned count = 0;; count++) {
        gpio_put(PICO_DEFAULT_LED_PIN, count & 1);
        printf("blink %u\n", count);
        sleep_ms(500);
    }
}
