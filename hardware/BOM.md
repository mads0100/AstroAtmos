# Parts list

| Qty. | Part | Build notes |
|---:|---|---|
| 1 | [Seeed Studio XIAO ESP32-C3](https://wiki.seeedstudio.com/XIAO_ESP32C3_Getting_Started/) | USB-C, 2.4 GHz Wi-Fi. Use its supplied external Wi-Fi antenna. |
| 1 | [Adafruit BMP581 breakout #6407](https://www.adafruit.com/product/6407) | Station pressure. Default I²C address `0x47`. |
| 1 | [Adafruit SHT45 breakout #5665](https://www.adafruit.com/product/5665) | Ambient temperature and humidity. Default address `0x44`. A compatible SHT45 breakout can be used after checking its pinout. |
| 1 | [Adafruit Ultimate GPS breakout #746](https://www.adafruit.com/product/746) | PA1616S, UART and hardware PPS, onboard GPS antenna. |
| 1 optional | CR1220 coin cell | GPS RTC backup. Check the holder markings for polarity. |
| 1 | 82 × 45 mm solderless breadboard or matching soldered carrier | Used in the prototype. The XIAO mounts to this carrier. |
| As needed | 2.54 mm headers, short wire, optional STEMMA QT/Qwiic cable | Both sensors share 3.3 V, ground, SDA and SCL. |
| 1 | USB-C cable and regulated 5 V USB supply | Data-capable cable for initial USB programming. |
| 1 set | Printed case, double-sided mounting tape and lid fasteners | The installed prototype used 3M tape. Dry-fit and select screws to suit the printed pilot holes. |
| 1 optional | Compatible active GPS L1 antenna and adapter | Use if the onboard antenna lacks a view of the sky. |
| 1 optional | Travel router with Ethernet LAN and 2.4 GHz Wi-Fi | Field use with an Ethernet-connected mount. |

The parts list specifies the demonstrated board families. Check regional stock and pricing at purchase time.
