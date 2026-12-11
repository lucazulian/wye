; Over C++'s colors: the objects the Arduino core and its bundled libraries define for every
; sketch. Constants (HIGH, OUTPUT, LED_BUILTIN, A0) are in capitals, which C++'s query
; already colors.
((identifier) @variable.builtin
  (#any-of? @variable.builtin
    "Serial" "Serial1" "Serial2" "Serial3" "SerialUSB" "Wire" "Wire1" "SPI" "EEPROM" "Keyboard"
    "Mouse"))
