# ESP32-C3 Modbus Coil Toggle example

I was looking for a simple library for esp32 devices that implemented the modbus TCP/IP protocol and supported wifi but didn't also need a bunch of serial or RS-485 libraries to work. I came up mostly empty handed so I implemented the modbus protocol myself!

## What is does?

This is just a simple example that whenever you press a button connected to GPIO 6 it reads and then toggles modbus coil address 0 (unit_id 1 because it's not fully implemented) 

## Implementation

This is built with Platform IO using the ESP-IDF framework and FreeRTOS so Arduino users may have some difficulty porting this over. This example was intented to have no dependencides as possible and to be a single `main.c` file so it's dead simple to understand if you've done any networking in C or have used FreeRTOS before.