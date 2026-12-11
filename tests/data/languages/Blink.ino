// Blinks the built-in LED and reports on the serial port.
const int interval = 500;
unsigned long last = 0;
bool on = false;

void setup() {
  pinMode(LED_BUILTIN, OUTPUT);
  Serial.begin(9600);
}

void loop() {
  if (millis() - last >= interval) {
    last = millis();
    on = !on;
    digitalWrite(LED_BUILTIN, on ? HIGH : LOW);
    Serial.println(analogRead(A0));
  }
}
