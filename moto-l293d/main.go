// L293D WiFi control for ESP32-C3, written in TinyGo. Control motors from your
// phone's browser. This is the TinyGo port of sketch_nov29a.ino and uses the same wiring.
//
// MODE 1 (default, useAccessPoint = true):
//
//	The ESP32 creates its own WiFi network. On your phone, join
//	"L293D-Motor" (password below), then open http://192.168.4.1
//
// MODE 2 (useAccessPoint = false):
//
//	The ESP32 joins your home WiFi. Watch the serial monitor to see its IP,
//	then open http://<that IP> on a phone on the same WiFi.
//
// Build and flash (ESP32-C3 Super Mini):
//
//	tinygo flash -target esp32c3-supermini -size short -monitor .
//
// WiFi names and passwords can be overridden at build time:
//
//	tinygo flash -target esp32c3-supermini -monitor \
//	  -ldflags="-X main.apPass=secret123 -X main.homeSSID=MyWifi -X main.homePass=pw" .
package main

import (
	"device/esp"
	_ "embed"
	"machine"
	"net/netip"
	"strconv"
	"sync"
	"time"

	"github.com/soypat/lneto/http/httphi"
	nl "tinygo.org/x/drivers/netlink"
	"tinygo.org/x/espradio"
	link "tinygo.org/x/espradio/netlink"
)

// ---------- WiFi settings ----------
const useAccessPoint = true

var (
	apSSID   = "L293D-Motor"
	apPass   = "motor1234"      // change it; must be 8+ characters
	homeSSID = "YOUR_WIFI_NAME" // used only when useAccessPoint = false
	homePass = "YOUR_WIFI_PASSWORD"
)

const apIP = "192.168.4.1"

// TX power in units of 0.25 dBm. 34 = 8.5 dBm, which helps on many C3 Super Mini boards.
const maxTxPower = 34

// ---------- Pins (same as the Arduino sketch) ----------
const (
	ENA = machine.GPIO3 // Motor A
	IN1 = machine.GPIO4
	IN2 = machine.GPIO5
	ENB = machine.GPIO6 // Motor B
	IN3 = machine.GPIO7
	IN4 = machine.GPIO10
)

const pwmPeriod = 1e9 / 1000 // 1 kHz, in nanoseconds

// Motors buzz instead of turning when the duty is too low to beat friction.
const (
	minSpeed = 150                    // any non-zero speed is raised to at least this
	kickTime = 150 * time.Millisecond // full power for this long when starting / reversing
)

// Safety: stop motors if no command arrives for this long (0 = disabled).
const failsafe time.Duration = 0

//go:embed index.html
var page string

// ---------- Motor control ----------

var pwm = machine.PWM0 // one LEDC timer drives both enable pins

type Motor struct {
	name     string
	en       machine.Pin
	inA, inB machine.Pin
	ch       uint8
	speed    int  // 0..255
	state    byte // 'f' forward, 'r' reverse, 's' stop, 'x' brake
}

var (
	motorA = Motor{name: "A", en: ENA, inA: IN1, inB: IN2, speed: 255, state: 's'}
	motorB = Motor{name: "B", en: ENB, inA: IN3, inB: IN4, speed: 255, state: 's'}

	mu      sync.Mutex // handlers run on several goroutines
	lastCmd time.Time
	bootAt  = time.Now()
)

// setDuty writes a 0..255 duty to the motor's enable pin.
func (m *Motor) setDuty(d int) {
	pwm.Set(m.ch, uint32(d)*pwm.Top()/255)
}

func runDuty(speed int) int {
	if speed <= 0 {
		return 0
	}
	return max(speed, minSpeed)
}

// apply drives the pins for m.state. kick = true starts at full power
// (the caller waits kickTime, then calls apply again without kick).
func (m *Motor) apply(kick bool) {
	duty := runDuty(m.speed)
	if kick {
		duty = 255
	}
	switch m.state {
	case 'f':
		m.inA.High()
		m.inB.Low()
		m.setDuty(duty)
	case 'r':
		m.inA.Low()
		m.inB.High()
		m.setDuty(duty)
	case 'x':
		m.inA.Low()
		m.inB.Low()
		m.setDuty(255)
	default:
		m.inA.Low()
		m.inB.Low()
		m.setDuty(0)
		m.state = 's'
	}
}

func isRunning(s byte) bool { return s == 'f' || s == 'r' }

// command sets new states for one or both motors, kicking any that start or
// change direction. b may be nil. Caller must hold mu.
func command(a *Motor, sa byte, b *Motor, sb byte) {
	kickA := isRunning(sa) && sa != a.state && runDuty(a.speed) > 0
	kickB := b != nil && isRunning(sb) && sb != b.state && runDuty(b.speed) > 0
	a.state = sa
	a.apply(kickA)
	if b != nil {
		b.state = sb
		b.apply(kickB)
	}
	if kickA || kickB {
		time.Sleep(kickTime)
		a.apply(false)
		if b != nil {
			b.apply(false)
		}
	}
}

func setupMotor(m *Motor) {
	m.inA.Configure(machine.PinConfig{Mode: machine.PinOutput})
	m.inB.Configure(machine.PinConfig{Mode: machine.PinOutput})
	ch, err := pwm.Channel(m.en)
	failIfErr("PWM channel for motor "+m.name, err)
	m.ch = ch
	m.apply(false)
}

// ---------- Status ----------

// resetReasonText says why the ESP32-C3 last restarted. Shown on the phone page.
// Codes are from ESP-IDF soc/esp32c3/include/soc/reset_reasons.h.
func resetReasonText() string {
	switch esp.RTC_CNTL.GetRESET_STATE_RESET_CAUSE_PROCPU() {
	case 0x01:
		return "power on"
	case 0x0F:
		return "BROWNOUT - power dropped too low"
	case 0x07, 0x08, 0x09, 0x0B, 0x0D, 0x10, 0x11, 0x12:
		return "watchdog"
	case 0x03, 0x0C:
		return "software restart"
	case 0x15, 0x16:
		return "USB reset"
	default:
		return "other"
	}
}

// statusJSON appends the JSON status of both motors to dst. Caller must hold mu.
func statusJSON(dst []byte) []byte {
	appendMotor := func(dst []byte, m *Motor) []byte {
		dst = append(dst, `{"state":"`...)
		dst = append(dst, m.state)
		dst = append(dst, `","speed":`...)
		dst = strconv.AppendInt(dst, int64(m.speed), 10)
		return append(dst, '}')
	}
	dst = append(dst, `{"a":`...)
	dst = appendMotor(dst, &motorA)
	dst = append(dst, `,"b":`...)
	dst = appendMotor(dst, &motorB)
	dst = append(dst, `,"up":`...)
	dst = strconv.AppendInt(dst, int64(time.Since(bootAt)/time.Second), 10)
	dst = append(dst, `,"rst":"`...)
	dst = append(dst, resetReasonText()...)
	return append(dst, `"}`...)
}

func respondStatus(exch *httphi.Exchange) {
	var buf [160]byte
	exch.Respond(httphi.StatusOK, "application/json", statusJSON(buf[:0]))
}

// ---------- HTTP handlers ----------

var serverIP string

// handleRoot serves the page on "/". "/" is also the catch-all, so any other
// URL (phone's internet checks, wrong address) is redirected to our page.
func handleRoot(exch *httphi.Exchange) {
	path := string(exch.RequestPath())
	if path == "/" {
		println("Page requested by phone")
		exch.RespondString(httphi.StatusOK, "text/html", page)
		return
	}
	println("Request:", string(exch.RequestHeader("Host"))+path, "-> redirect")
	exch.StageHeader("Location", "http://"+serverIP+"/")
	exch.RespondString(httphi.StatusFound, "text/plain", "")
}

func handleStatus(exch *httphi.Exchange) {
	mu.Lock()
	defer mu.Unlock()
	respondStatus(exch)
}

// /cmd?m=a|b  [&d=f|r|s|x]  [&s=0..255]
func handleCmd(exch *httphi.Exchange) {
	mu.Lock()
	defer mu.Unlock()
	m := &motorA
	if v, _ := exch.RequestQueryValue("m"); string(v) == "b" {
		m = &motorB
	}
	if v, ok := exch.RequestQueryValue("s"); ok {
		n, _ := strconv.Atoi(string(v))
		m.speed = min(max(n, 0), 255)
	}
	s := m.state
	if v, ok := exch.RequestQueryValue("d"); ok && len(v) > 0 {
		s = v[0]
	}
	command(m, s, nil, 0)
	lastCmd = time.Now()
	println("Motor", m.name, "->", string(m.state), "@", m.speed)
	respondStatus(exch)
}

// /drive?d=f|b|l|r|s  — both motors together, like a car.
// If the car turns when you press Forward, swap the two wires of one motor.
func handleDrive(exch *httphi.Exchange) {
	mu.Lock()
	defer mu.Unlock()
	var d byte
	if v, _ := exch.RequestQueryValue("d"); len(v) > 0 {
		d = v[0]
	}
	switch d {
	case 'f':
		command(&motorA, 'f', &motorB, 'f')
	case 'b':
		command(&motorA, 'r', &motorB, 'r')
	case 'l':
		command(&motorA, 'r', &motorB, 'f')
	case 'r':
		command(&motorA, 'f', &motorB, 'r')
	default:
		command(&motorA, 's', &motorB, 's')
	}
	lastCmd = time.Now()
	println("Drive ->", string(d))
	respondStatus(exch)
}

// failsafeLoop stops the motors if no command arrives for failsafe.
func failsafeLoop() {
	for {
		time.Sleep(100 * time.Millisecond)
		mu.Lock()
		if time.Since(lastCmd) > failsafe && (motorA.state != 's' || motorB.state != 's') {
			motorA.state, motorB.state = 's', 's'
			motorA.apply(false)
			motorB.apply(false)
			println("Failsafe: no command, motors stopped")
		}
		mu.Unlock()
	}
}

// ---------- main ----------

func main() {
	time.Sleep(time.Second) // give the serial monitor time to attach

	failIfErr("PWM configure", pwm.Configure(machine.PWMConfig{Period: pwmPeriod}))
	setupMotor(&motorA)
	setupMotor(&motorB)

	lnk := &link.Esplink{MaxTxPower: maxTxPower}
	if useAccessPoint {
		failIfErr("starting AP", lnk.NetConnectAP(link.APConnectParams{
			APConfig: espradio.APConfig{
				SSID:     apSSID,
				Password: apPass,
				Channel:  6,
			},
			StaticAddr:       netip.MustParseAddr(apIP),
			EnableDHCPServer: true,
			MaxUDPPorts:      2,
			MaxTCPPorts:      4,
			PassivePeers:     64,
		}))
	} else {
		println("Connecting to WiFi", homeSSID+"...")
		failIfErr("connecting to WiFi", lnk.NetConnect(&nl.ConnectParams{
			Ssid:       homeSSID,
			Passphrase: homePass,
		}))
	}
	addr, err := lnk.Addr()
	failIfErr("reading IP address", err)
	serverIP = addr.String()
	if useAccessPoint {
		println("Join WiFi \"" + apSSID + "\" then open http://" + serverIP)
	} else {
		println("Connected! Open http://" + serverIP + " on your phone")
	}

	var mux httphi.MuxSlice
	mux.Handle("/", handleRoot)
	mux.Handle("/status", handleStatus)
	mux.Handle("/cmd", handleCmd)
	mux.Handle("/drive", handleDrive)

	const maxConns, memPerConn = 4, 2048
	var router httphi.Router
	failIfErr("configuring router", router.Configure(&mux,
		httphi.DefaultRouterConfig(maxConns, memPerConn, mux.MaxPathValues())))
	defer router.Shutdown()

	if failsafe > 0 {
		go failsafeLoop()
	}

	println("Web server started")
	failIfErr("web server", lnk.ListenAndServe(&router, 80)) // blocks
}

func failIfErr(action string, err error) {
	for err != nil {
		println("stopped after failure:", action+":", err.Error())
		time.Sleep(time.Second)
	}
}
