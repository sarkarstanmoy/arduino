# L293d and Esp32 wiring

Wiring

L293D pinout (the notch or dot marks the end with pins 1 and 16):

          ┌───U───┐
 EN1,2  1 │       │ 16  VCC1 (logic 5V)
   IN1  2 │       │ 15  IN4
  OUT1  3 │       │ 14  OUT4
   GND  4 │ L293D │ 13  GND
   GND  5 │       │ 12  GND
  OUT2  6 │       │ 11  OUT3
   IN2  7 │       │ 10  IN3
  VCC2  8 │       │  9  EN3,4
          └───────┘
L293D pin	Connect to
1 (EN1,2)	ESP32-C3 GPIO3
2 (IN1)	GPIO4
7 (IN2)	GPIO5
9 (EN3,4)	GPIO6
10 (IN3)	GPIO7
15 (IN4)	GPIO10
3 and 6 (OUT1, OUT2)	Motor A's two wires
11 and 14 (OUT3, OUT4)	Motor B's two wires
16 (VCC1)	ESP32-C3 5V pin (power comes from USB)
8 (VCC2)	Motor battery + (4.5–36 V, e.g. 4×AA or a 2S Li-ion pack)
4, 5, 12, 13	GND: battery − and ESP32 GND tied together
