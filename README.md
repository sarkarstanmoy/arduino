# Arduino Projects

A collection of Arduino and ESP32 sketches for motor control and OLED animation.

## Projects

| Project | Board | Description |
|---|---|---|
| [OLED Horse](./OLEDHorse/) | Arduino | Plays a galloping-horse animation on a 128 x 64 I2C SSD1306 OLED |
| [ESP32-C3 Motor Control](./moto-l293d/) | ESP32-C3 | Controls two DC motors through an L293D and provides a mobile-friendly Wi-Fi control page |

## L293D and ESP32-C3 wiring

### L293D pinout

```text
           L293D
        ┌─────────┐
  EN1/2 │ 1     16 │ VCC1
    IN1 │ 2     15 │ IN4
   OUT1 │ 3     14 │ OUT4
    GND │ 4     13 │ GND
    GND │ 5     12 │ GND
   OUT2 │ 6     11 │ OUT3
    IN2 │ 7     10 │ IN3
   VCC2 │ 8      9 │ EN3/4
        └─────────┘
```

### Pin connections

| L293D pin | ESP32-C3 or motor connection |
|---:|---|
| 1 - EN1,2 | GPIO 3 |
| 2 - IN1 | GPIO 4 |
| 7 - IN2 | GPIO 5 |
| 9 - EN3,4 | GPIO 6 |
| 10 - IN3 | GPIO 7 |
| 15 - IN4 | GPIO 10 |
| 3 and 6 - OUT1, OUT2 | Motor A two wires |
| 11 and 14 - OUT3, OUT4 | Motor B two wires |
| 16 - VCC1 | ESP32-C3 5 V pin |
| 8 - VCC2 | Motor power positive, 4.5-36 V |
| 4, 5, 12, 13 - GND | Join ESP32 GND and motor battery negative |

> **Warning:** Never connect motor power directly to the ESP32-C3 pins. Connect all grounds together, and use a motor supply rated for the motors.

## Wi-Fi motor control

The sketch in [moto-l293d](./moto-l293d/) includes two operating modes:

### Access point mode

This is the default:

```cpp
const bool USE_ACCESS_POINT = true;
```

1. Upload `sketch_nov29a.ino` to an ESP32-C3 with the Arduino-ESP32 core 3.x.
2. Connect a phone or computer to the **L293D-Motor** Wi-Fi network.
3. Enter the password **motor1234**, then open [http://192.168.4.1](http://192.168.4.1).

Change `AP_SSID` and `AP_PASS` in the sketch before upload if needed.

### Existing Wi-Fi mode

Set `USE_ACCESS_POINT` to `false`, then replace `HOME_SSID` and `HOME_PASS` with your network credentials:

```cpp
const bool USE_ACCESS_POINT = false;
```

Open the Arduino Serial Monitor at 115200 baud to find the ESP32-C3 IP address. Then open `http://<ESP32-IP>` from a device on the same network.

### TinyGo version

[moto-l293d/main.go](./moto-l293d/main.go) is a TinyGo port of the sketch, with the same pins, web page and endpoints. It uses [espradio](https://github.com/tinygo-org/espradio) for Wi-Fi. You need TinyGo 0.43 or newer.

```sh
cd moto-l293d
tinygo flash -target esp32c3-supermini -size short -monitor .
```

Use `-target esp32c3-generic` for other ESP32-C3 boards. To change the Wi-Fi names or passwords without editing the code, pass them at build time, for example `-ldflags="-X main.apPass=newpass123"`. To join your home Wi-Fi, set `useAccessPoint = false` in `main.go` and pass `-X main.homeSSID=... -X main.homePass=...`.

Differences from the Arduino sketch:

- There is no captive-portal DNS, so open `http://192.168.4.1` yourself. Other URLs on the board's IP still redirect to the control page.
- The access point does not change the idle timeout for connected phones. The page's 2-second status poll keeps the phone connected.

## OLED horse animation

The sketch in [OLEDHorse](./OLEDHorse/) animates 15 frames on a 128 x 64 I2C SSD1306 display.

It uses the following libraries:

- `Adafruit_GFX`
- `Adafruit_SSD1306`
- Arduino `Wire`
- Arduino `SPI`

The display address is `0x3C`, and reset is configured as GPIO 4.

## Arduino IDE setup

1. Install a compatible board package for your Arduino or ESP32 board.
2. Install the OLED sketch libraries through **Sketch > Include Library > Manage Libraries**.
3. Open the `.ino` file from its project folder.
4. Select the board and port under **Tools**.
5. Upload the sketch.
