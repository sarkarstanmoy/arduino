/*
  DRV8833 WiFi control for ESP32-C3 — drive the car from your phone's browser.

  Wiring (DRV8833 module):
    VM      -> battery +            GND   -> common GND (ESP32 + battery)
    nSLEEP  -> ESP32 3V3 (EEP/SLP/STBY on some boards — must be HIGH)
    AIN1    -> GPIO4                AIN2  -> GPIO3     (Motor A / left)
    BIN1    -> GPIO1                BIN2  -> GPIO0     (Motor B / right)
    AOUT1/AOUT2 -> left motor       BOUT1/BOUT2 -> right motor
    nFAULT  -> not connected
  Avoid GPIO2, 8, 9 (strapping pins / LED / BOOT button).

  MODE 1 (default, USE_ACCESS_POINT = true):
    The ESP32 creates its own WiFi network. On your phone, join
    "DRV8833-Car" (password below), then open  http://192.168.4.1

  MODE 2 (USE_ACCESS_POINT = false):
    The ESP32 joins your home WiFi. Open the Serial Monitor to see its IP,
    then open  http://<that IP>  on a phone on the same WiFi.

  Board: "ESP32C3 Dev Module" | Arduino-ESP32 core 3.x | USB CDC On Boot: Enabled
*/

#include <WiFi.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <esp_wifi.h>
#include <esp_system.h>

// ---------- WiFi settings ----------
const bool USE_ACCESS_POINT = true;

const char *AP_SSID = "DRV8833-Car";
const char *AP_PASS = "motor1234";        // change it; must be 8+ characters

const char *HOME_SSID = "YOUR_WIFI_NAME";  // used only when USE_ACCESS_POINT = false
const char *HOME_PASS = "YOUR_WIFI_PASSWORD";

// ---------- Pins (DRV8833 has no EN pins — PWM goes on the IN pins) ----------
const int AIN1 = 4, AIN2 = 3;   // Motor A (left)
const int BIN1 = 1, BIN2 = 0;   // Motor B (right)

const int PWM_FREQ = 20000;     // 20 kHz: silent, fine for DRV8833
const int PWM_RES  = 8;         // duty 0..255

// Motors buzz instead of turning when the duty is too low to beat friction.
const int MIN_SPEED  = 150;  // any non-zero speed is raised to at least this
const int MAX_SPEED  = 255;  // lower this (e.g. 170) if the battery is above ~6V
const int KICK_MS    = 150;  // full power for this long when starting / reversing

// Safety: stop motors if no command arrives for this long (0 = disabled)
const unsigned long FAILSAFE_MS = 0;

struct Motor { const char *name; int in1, in2; int speed; char state; };
Motor motorA = {"A", AIN1, AIN2, 255, 's'};
Motor motorB = {"B", BIN1, BIN2, 255, 's'};

WebServer server(80);
DNSServer dns;            // captive portal: any website name -> this ESP32
unsigned long lastCmd = 0;

// ---------- Motor control ----------
int runDuty(int speed) {
  if (speed <= 0) return 0;
  return constrain(max(speed, MIN_SPEED), 0, MAX_SPEED);
}

/*
  DRV8833 truth table (slow-decay PWM — smoother at low speed):
    forward : IN1 = HIGH,          IN2 = PWM(255 - duty)
    reverse : IN1 = PWM(255-duty), IN2 = HIGH
    coast   : IN1 = LOW,           IN2 = LOW
    brake   : IN1 = HIGH,          IN2 = HIGH
*/
// kick = true: start at full power (caller waits KICK_MS, then calls apply() again)
void apply(Motor &m, bool kick = false) {
  int duty = kick ? MAX_SPEED : runDuty(m.speed);
  switch (m.state) {
    case 'f': ledcWrite(m.in1, 255);        ledcWrite(m.in2, 255 - duty); break;
    case 'r': ledcWrite(m.in1, 255 - duty); ledcWrite(m.in2, 255);        break;
    case 'x': ledcWrite(m.in1, 255);        ledcWrite(m.in2, 255);        break; // brake
    default:  ledcWrite(m.in1, 0);          ledcWrite(m.in2, 0); m.state = 's';  // coast
  }
}

bool isRunning(char s) { return s == 'f' || s == 'r'; }

// Set new states for one or both motors, kicking any that start or change direction.
void command(Motor &a, char sa, Motor *b = nullptr, char sb = 0) {
  bool kickA = isRunning(sa) && sa != a.state && runDuty(a.speed) > 0;
  bool kickB = b && isRunning(sb) && sb != b->state && runDuty(b->speed) > 0;
  a.state = sa;           apply(a, kickA);
  if (b) { b->state = sb; apply(*b, kickB); }
  if (kickA || kickB) {
    delay(KICK_MS);
    apply(a);
    if (b) apply(*b);
  }
}

void setupMotor(Motor &m) {
  ledcAttach(m.in1, PWM_FREQ, PWM_RES);
  ledcAttach(m.in2, PWM_FREQ, PWM_RES);
  apply(m);
}

// ---------- Web page ----------
const char PAGE[] PROGMEM = R"HTML(
<!doctype html><html><head>
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>DRV8833 Car</title>
<style>
 body{font-family:sans-serif;background:#111;color:#eee;margin:0;padding:16px;text-align:center}
 h1{font-size:22px;margin:4px 0 12px}
 .card{background:#222;border-radius:14px;padding:14px;margin:12px auto;max-width:420px}
 .row{display:flex;gap:8px;margin:8px 0}
 button{flex:1;padding:18px 0;font-size:18px;border:0;border-radius:10px;color:#fff;touch-action:manipulation}
 .f{background:#2a8f3c}.r{background:#c0392b}.s{background:#555}.x{background:#d68910}
 .all{background:#900;width:100%;max-width:420px;padding:20px 0;font-size:20px}
 input[type=range]{width:100%;height:36px}
 #st{font-size:13px;color:#aaa;margin-top:8px}
</style></head><body>
<h1>DRV8833 Car Control</h1>
<div class="card"><b>Drive (both motors)</b>
 <div class="row"><button class="f" onclick="drive('f')">&#9650; Forward</button></div>
 <div class="row">
  <button class="s" onclick="drive('l')">&#9664; Left</button>
  <button class="x" onclick="drive('s')">Stop</button>
  <button class="s" onclick="drive('r')">Right &#9654;</button>
 </div>
 <div class="row"><button class="r" onclick="drive('b')">&#9660; Back</button></div>
 <div class="row"><button class="x" onclick="drive('x')">Brake</button></div>
</div>
<div id="cards"></div>
<button class="all" onclick="cmd('a','s');cmd('b','s')">STOP ALL</button>
<div id="st">ready</div>
<div id="diag" style="font-size:13px;color:#aaa;margin-top:4px">-</div>
<script>
['a','b'].forEach(m=>{
 document.getElementById('cards').insertAdjacentHTML('beforeend',`
 <div class="card"><b>Motor ${m.toUpperCase()}</b> &nbsp; <span id="lbl${m}">-</span>
  <div class="row">
   <button class="f" onclick="cmd('${m}','f')">Forward</button>
   <button class="r" onclick="cmd('${m}','r')">Reverse</button>
  </div>
  <div class="row">
   <button class="s" onclick="cmd('${m}','s')">Stop</button>
   <button class="x" onclick="cmd('${m}','x')">Brake</button>
  </div>
  Speed: <span id="v${m}">255</span>
  <input type="range" min="0" max="255" value="255" id="sp${m}"
   oninput="document.getElementById('v${m}').textContent=this.value"
   onchange="cmd('${m}','',this.value)">
 </div>`);
});
const names={f:'FORWARD',r:'REVERSE',s:'STOPPED',x:'BRAKE'};
function show(j){
 ['a','b'].forEach(m=>{
  document.getElementById('lbl'+m).textContent=names[j[m].state]+' @ '+j[m].speed;
  document.getElementById('sp'+m).value=j[m].speed;
  document.getElementById('v'+m).textContent=j[m].speed;
 });
 diag.textContent='running '+j.up+' s | last restart: '+j.rst;
 diag.style.color=j.rst.startsWith('BROWNOUT')?'#f66':'#aaa';
}
function cmd(m,d,s){
 let q='/cmd?m='+m+(d?'&d='+d:'')+(s!==undefined?'&s='+s:'');
 fetch(q).then(r=>r.json()).then(j=>{show(j);st.textContent='ok';})
  .catch(()=>st.textContent='connection lost');
}
function drive(d){
 fetch('/drive?d='+d).then(r=>r.json()).then(j=>{show(j);st.textContent='ok';})
  .catch(()=>st.textContent='connection lost');
}
// Keep-alive: ask for status every 2 s so the link stays active
// and you see immediately if the connection is lost.
function poll(){
 fetch('/status',{signal:AbortSignal.timeout(1500)}).then(r=>r.json())
  .then(j=>{show(j);st.textContent='connected';st.style.color='#6c6';})
  .catch(()=>{st.textContent='connection lost';st.style.color='#f66';});
}
poll(); setInterval(poll,2000);
</script></body></html>
)HTML";

// Why did the ESP32 last restart? Shown on the phone page.
const char *resetReasonText() {
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON:  return "power on";
    case ESP_RST_BROWNOUT: return "BROWNOUT - power dropped too low";
    case ESP_RST_PANIC:    return "crash (panic)";
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:      return "watchdog";
    case ESP_RST_SW:       return "software restart";
    case ESP_RST_EXT:      return "reset button";
    default:               return "other";
  }
}

String statusJson() {
  char buf[256];
  snprintf(buf, sizeof(buf),
           "{\"a\":{\"state\":\"%c\",\"speed\":%d},\"b\":{\"state\":\"%c\",\"speed\":%d},"
           "\"up\":%lu,\"rst\":\"%s\"}",
           motorA.state, motorA.speed, motorB.state, motorB.speed,
           millis() / 1000, resetReasonText());
  return String(buf);
}

void handleRoot() {
  Serial.println("Page requested by phone");
  server.send_P(200, "text/html", PAGE);
}

// Any other URL (phone's internet checks, wrong address) -> send to our page
void handleNotFound() {
  Serial.printf("Request: %s%s -> redirect\n",
                server.hostHeader().c_str(), server.uri().c_str());
  IPAddress ip = USE_ACCESS_POINT ? WiFi.softAPIP() : WiFi.localIP();
  server.sendHeader("Location", String("http://") + ip.toString() + "/", true);
  server.send(302, "text/plain", "");
}
void handleStatus() { server.send(200, "application/json", statusJson()); }

// /cmd?m=a|b  [&d=f|r|s|x]  [&s=0..255]
void handleCmd() {
  Motor &m = (server.arg("m") == "b") ? motorB : motorA;
  if (server.hasArg("s")) m.speed = constrain(server.arg("s").toInt(), 0, 255);
  char s = server.hasArg("d") ? server.arg("d").charAt(0) : m.state;
  command(m, s);
  lastCmd = millis();
  Serial.printf("Motor %s -> %c @ %d\n", m.name, m.state, m.speed);
  server.send(200, "application/json", statusJson());
}

// /drive?d=f|b|l|r|s|x  — both motors together, like a car
// If the car turns when you press Forward, swap the two wires of one motor.
void handleDrive() {
  char d = server.arg("d").charAt(0);
  switch (d) {
    case 'f': command(motorA, 'f', &motorB, 'f'); break;
    case 'b': command(motorA, 'r', &motorB, 'r'); break;
    case 'l': command(motorA, 'r', &motorB, 'f'); break;
    case 'r': command(motorA, 'f', &motorB, 'r'); break;
    case 'x': command(motorA, 'x', &motorB, 'x'); break;
    default:  command(motorA, 's', &motorB, 's');
  }
  lastCmd = millis();
  Serial.printf("Drive -> %c\n", d);
  server.send(200, "application/json", statusJson());
}

// ---------- Setup / loop ----------
void setup() {
  Serial.begin(115200);
  delay(1000);
  setupMotor(motorA);
  setupMotor(motorB);

  if (USE_ACCESS_POINT) {
    WiFi.mode(WIFI_AP);
    WiFi.softAP(AP_SSID, AP_PASS);
    WiFi.setTxPower(WIFI_POWER_8_5dBm);   // helps on many C3 Super Mini boards
    delay(200);
    esp_wifi_set_inactive_time(WIFI_IF_AP, 600);  // don't drop a quiet phone after 5 min
    dns.start(53, "*", WiFi.softAPIP());
    WiFi.onEvent([](WiFiEvent_t e, WiFiEventInfo_t info) {
      Serial.println("Phone connected to ESP32 WiFi");
    }, ARDUINO_EVENT_WIFI_AP_STACONNECTED);
    Serial.printf("\nJoin WiFi \"%s\" then open http://%s\n",
                  AP_SSID, WiFi.softAPIP().toString().c_str());
  } else {
    WiFi.mode(WIFI_STA);
    WiFi.setSleep(false);         // more reliable connection
    WiFi.setAutoReconnect(true);  // rejoin home WiFi if it drops
    WiFi.begin(HOME_SSID, HOME_PASS);
    WiFi.setTxPower(WIFI_POWER_8_5dBm);
    Serial.print("\nConnecting to WiFi");
    while (WiFi.status() != WL_CONNECTED) { delay(500); Serial.print("."); }
    Serial.printf("\nConnected! Open http://%s on your phone\n",
                  WiFi.localIP().toString().c_str());
  }

  server.on("/", handleRoot);
  server.on("/status", handleStatus);
  server.on("/cmd", handleCmd);
  server.on("/drive", handleDrive);
  server.onNotFound(handleNotFound);
  server.begin();
  Serial.println("Web server started");
}

void loop() {
  if (USE_ACCESS_POINT) dns.processNextRequest();
  server.handleClient();

  if (FAILSAFE_MS && millis() - lastCmd > FAILSAFE_MS &&
      (motorA.state != 's' || motorB.state != 's')) {
    motorA.state = 's'; motorB.state = 's';
    apply(motorA); apply(motorB);
    Serial.println("Failsafe: no command, motors stopped");
  }
}
