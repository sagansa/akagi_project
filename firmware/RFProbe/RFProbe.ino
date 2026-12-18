#include <Arduino.h>
#include <RCSwitch.h>

namespace {
constexpr uint8_t RF_DATA_PIN = 27;
RCSwitch receiver;
}

void setup() {
  Serial.begin(115200);
  pinMode(RF_DATA_PIN, INPUT);
  receiver.enableReceive(digitalPinToInterrupt(RF_DATA_PIN));

  Serial.println();
  Serial.println("FireLink RF probe");
  Serial.println("Press the smoke alarm's TEST button; do not create smoke.");
  Serial.println("Only protocols decoded by RC-Switch appear here.");
}

void loop() {
  if (!receiver.available()) {
    delay(5);
    return;
  }

  const unsigned long value = receiver.getReceivedValue();
  const unsigned int bitLength = receiver.getReceivedBitlength();
  const unsigned int protocol = receiver.getReceivedProtocol();

  Serial.print("RF code: ");
  if (value == 0) {
    Serial.println("not decoded");
  } else {
    Serial.println(value);
  }
  Serial.print("Bits: ");
  Serial.println(bitLength);
  Serial.print("Protocol: ");
  Serial.println(protocol);
  Serial.println("---");

  receiver.resetAvailable();
}
