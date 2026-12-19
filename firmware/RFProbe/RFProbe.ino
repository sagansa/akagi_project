#include <Arduino.h>

// Raw RF pulse probe -- replaces the RCSwitch probe for diagnosis.
//
// RCSwitch is deliberately NOT used here: it installs its own interrupt
// handler on the data pin and we cannot attach two handlers to one pin.
// This sketch records every level change itself and dumps any burst that
// ends with >= 5 ms of silence, so we can see real pulse timings even
// when RCSwitch cannot decode them.

namespace {
constexpr uint8_t RF_DATA_PIN = 27;
constexpr uint16_t GAP_US = 5000;         // silence that ends a burst
constexpr uint16_t GLITCH_US = 25;        // spikes below this are receiver noise
constexpr size_t MIN_BURST_PULSES = 16;   // fewer pulses => noise, ignored
constexpr size_t BURST_MAX = 256;         // pulses kept per burst
constexpr size_t RING_SIZE = 4096;        // power of two
constexpr size_t PRINT_WIDTHS = 128;      // raw widths shown per burst
constexpr uint32_t REPORT_COOLDOWN_MS = 1000;

volatile uint16_t s_ringWidth[RING_SIZE];
volatile bool s_ringLevel[RING_SIZE];
volatile size_t s_head = 0;   // next write slot (ISR)
volatile size_t s_tail = 0;   // next read slot (loop)
volatile uint32_t s_lastEdgeUs = 0;
volatile bool s_overflow = false;

uint16_t burstWidth[BURST_MAX];
bool burstLevel[BURST_MAX];
size_t burstLen = 0;
bool burstTruncated = false;
uint32_t suppressUntil = 0;
uint32_t burstNumber = 0;

// Noise-cleaned copy of the burst, shared by the hint decoders.
uint16_t cleanWidth[BURST_MAX];
bool cleanLevel[BURST_MAX];
size_t cleanLen = 0;
}

void IRAM_ATTR onRfEdge() {
  const uint32_t now = micros();
  const uint32_t width = now - s_lastEdgeUs;
  s_lastEdgeUs = now;
  const size_t head = s_head;
  const size_t next = (head + 1) & (RING_SIZE - 1);
  if (next == s_tail) {  // loop fell behind; drop this edge and flag
    s_overflow = true;
    return;
  }
  s_ringWidth[head] = static_cast<uint16_t>(width > 65535u ? 65535u : width);
  s_ringLevel[head] = !digitalRead(RF_DATA_PIN);  // level that just ENDED (lasted `width`)
  s_head = next;
}

void setup() {
  Serial.begin(115200);
  pinMode(RF_DATA_PIN, INPUT);
  attachInterrupt(digitalPinToInterrupt(RF_DATA_PIN), onRfEdge, CHANGE);
  Serial.println();
  Serial.println("FireLink RF probe (raw pulse capture)");
  Serial.println("Hold the smoke alarm 30-50 cm from the receiver, then press TEST.");
  Serial.println("Any burst followed by >=5 ms of silence is dumped with raw timings.");
}

void resetBurst() {
  burstLen = 0;
  burstTruncated = false;
}

void printCode(uint32_t code, size_t bits) {
  Serial.print("EV1527-like guess: 0x");
  uint32_t divisor = 1;
  for (size_t shift = bits; shift > 4; shift -= 4) divisor *= 16;
  for (uint32_t d = divisor; d > 0; d /= 16) {
    const uint32_t digit = (code / d) % 16;
    Serial.print(static_cast<char>(digit < 10 ? '0' + digit : 'A' + digit - 10));
  }
  Serial.print("  (");
  Serial.print(bits);
  Serial.println(" bits)");
}

// Bucketed width histogram: shows the real pulse clusters (short unit,
// long-high data bits, sync gap) even when no classifier matches, so an
// unknown protocol can be identified by eye from the bucket sizes.
void printHistogram() {
  const uint16_t edges[] = {25, 50, 100, 150, 200, 300, 400, 600, 900, 1500, 3000};
  const size_t nBuckets = sizeof(edges) / sizeof(edges[0]) + 1;  // 12
  size_t counts[12] = {0};
  for (size_t i = 0; i < burstLen; i++) {
    size_t b = 0;
    while (b < nBuckets - 1 && burstWidth[i] >= edges[b]) b++;
    counts[b]++;
  }
  Serial.println("width histogram:");
  uint16_t lo = 0;
  for (size_t b = 0; b < nBuckets; b++) {
    const uint16_t hi = (b < nBuckets - 1) ? edges[b] : 5000;
    if (counts[b] > 0) {
      Serial.print("  ");
      Serial.print(lo);
      Serial.print('-');
      Serial.print(hi);
      Serial.print("us: ");
      Serial.println(counts[b]);
    }
    lo = hi;
  }
}

// Fold sub-25 us noise spikes into their neighbours and rejoin pulses
// split by those spikes, so the hint decoders see clean alternating H/L
// pulses. Superheterodyne receivers emit those spikes between real
// pulses. The raw dump printed above stays the ground truth.
void cleanBurst() {
  cleanLen = 0;
  for (size_t i = 0; i < burstLen; i++) {
    if (burstWidth[i] < GLITCH_US) {  // noise spike: absorb into previous pulse
      if (cleanLen > 0) cleanWidth[cleanLen - 1] += burstWidth[i];
      continue;
    }
    if (cleanLen > 0 && cleanLevel[cleanLen - 1] == burstLevel[i]) {  // rejoin split pulse
      cleanWidth[cleanLen - 1] += burstWidth[i];
      continue;
    }
    cleanWidth[cleanLen] = burstWidth[i];
    cleanLevel[cleanLen] = burstLevel[i];
    cleanLen++;
  }
}

void printCleaned() {
  Serial.print("cleaned sequence (");
  Serial.print(cleanLen);
  Serial.println(" pulses after noise folding):");
  for (size_t i = 0; i < cleanLen; i++) {
    Serial.print(cleanLevel[i] ? "H " : "L ");
    Serial.print(cleanWidth[i]);
    Serial.print("us  ");
    if ((i % 4) == 3) Serial.println();
  }
  if ((cleanLen % 4) != 0) Serial.println();
}

// Median width of the pulses at one level. The mark/space polarity of
// this regen receiver flips between bursts (the slicing point drifts),
// so the decoders detect per burst which level carries the short marks.
uint16_t medianOf(bool level) {
  static uint16_t v[BURST_MAX];
  size_t m = 0;
  for (size_t i = 0; i < cleanLen; i++) {
    if (cleanLevel[i] == level) v[m++] = cleanWidth[i];
  }
  if (m == 0) return 0;
  for (size_t i = 1; i < m; i++) {  // insertion sort, small array
    const uint16_t key = v[i];
    size_t x = i;
    while (x > 0 && v[x - 1] > key) {
      v[x] = v[x - 1];
      x--;
    }
    v[x] = key;
  }
  return v[m / 2];
}

// Hint-only classifier for EV1527-style fixed codes: estimate the short
// pulse unit from the lower quartile of the short widths -- a mixed 0/1
// frame is roughly half 1-unit and half 3-unit widths, so the plain
// median lands between them -- then read each H+L pair as a tri-bit 0/1.
// The raw widths printed above remain the ground truth; this is just a
// guess.
void decodeEv1527() {
  static uint16_t shortW[BURST_MAX];
  size_t m = 0;
  for (size_t i = 0; i < cleanLen; i++) {
    if (cleanWidth[i] <= 1500) shortW[m++] = cleanWidth[i];
  }
  if (m < 8) {
    Serial.println("No short pulses -- does not look like OOK fixed-code.");
    return;
  }
  for (size_t i = 1; i < m; i++) {  // insertion sort, small array
    const uint16_t key = shortW[i];
    size_t j = i;
    while (j > 0 && shortW[j - 1] > key) {
      shortW[j] = shortW[j - 1];
      j--;
    }
    shortW[j] = key;
  }
  const uint16_t unit = shortW[m / 4];  // lower quartile, see comment above
  Serial.print("short pulse unit ~ ");
  Serial.print(unit);
  Serial.println(" us");

  size_t i = 0;
  while (i < cleanLen && cleanLevel[i]) i++;  // align to the first carrier (LOW on this receiver)
  uint32_t code = 0;
  size_t bits = 0;
  bool anyFrame = false;
  for (; i + 1 < cleanLen; i += 2) {
    const float r = cleanWidth[i] / static_cast<float>(unit);
    const float s = cleanWidth[i + 1] / static_cast<float>(unit);
    if (r >= 0.5f && r <= 2.0f && s >= 2.0f && s <= 4.5f) {
      code <<= 1;
      bits++;
    } else if (r >= 2.0f && r <= 4.5f && s >= 0.5f && s <= 2.0f) {
      code = (code << 1) | 1;
      bits++;
    } else if (r >= 0.5f && r <= 2.0f && s >= 8.0f) {  // sync gap = frame end
      if (bits >= 20) {
        printCode(code, bits);
        anyFrame = true;
      }
      code = 0;
      bits = 0;
    } else {
      bits = 0;  // unclassifiable pair; restart the frame
      code = 0;
    }
  }
  if (bits >= 20) {
    printCode(code, bits);
    anyFrame = true;
  }
  if (!anyFrame) {
    Serial.println("No clean EV1527 pattern.");
    if (cleanLen < 50) {
      Serial.print("note: only ");
      Serial.print(cleanLen);
      Serial.println(" clean pulses captured; a full 24-bit EV1527 frame needs");
      Serial.println("~50 (sync included), so this burst may be fragmentary.");
    }
  }
}

// Hint decoder for constant-gap PWM ("slot") formats, which EV1527's
// tri-bit rules cannot see: each symbol is one carrier burst whose WIDTH
// carries the bit (two clear carrier-length clusters), separated by a
// roughly constant gap. Polarity-agnostic: carriers are the LONG pulses,
// whichever level they sit on. Splits the carrier widths at their widest
// gap; '?' marks a carrier fitting neither cluster (likely a frame
// marker or a corrupted symbol).
void decodeSlotPwm() {
  const uint16_t medH = medianOf(true);
  const uint16_t medL = medianOf(false);
  if (medH == 0 || medL == 0 || medH == medL) return;
  const bool carrierHigh = medH > medL;
  size_t i = 0;
  while (i + 1 < cleanLen && !(cleanLevel[i] == carrierHigh && cleanLevel[i + 1] != carrierHigh)) i++;  // align to a slot
  if (i + 1 >= cleanLen) return;
  static uint16_t carriers[BURST_MAX];
  static uint16_t sorted[BURST_MAX];
  size_t k = 0;
  for (; i + 1 < cleanLen; i += 2) {
    if (cleanLevel[i] != carrierHigh || cleanLevel[i + 1] == carrierHigh) return;  // lost alternation; give up
    carriers[k++] = cleanWidth[i];  // first element of the slot = carrier
  }
  if (k < 8) return;
  for (size_t j = 0; j < k; j++) sorted[j] = carriers[j];
  for (size_t j = 1; j < k; j++) {  // insertion sort, small array
    const uint16_t key = sorted[j];
    size_t x = j;
    while (x > 0 && sorted[x - 1] > key) {
      sorted[x] = sorted[x - 1];
      x--;
    }
    sorted[x] = key;
  }
  size_t split = 0;
  uint16_t bestDiff = 0;
  for (size_t j = 1; j < k; j++) {
    const uint16_t diff = sorted[j] - sorted[j - 1];
    if (diff > bestDiff) {
      bestDiff = diff;
      split = j;
    }
  }
  if (split == 0 || split == k || bestDiff < 300) return;  // no two clear clusters
  uint32_t shortSum = 0, longSum = 0;
  for (size_t j = 0; j < split; j++) shortSum += sorted[j];
  for (size_t j = split; j < k; j++) longSum += sorted[j];
  const uint16_t shortMean = shortSum / split;
  const uint16_t longMean = longSum / (k - split);
  const uint16_t tol = (longMean - shortMean) / 4;
  Serial.print("slot-PWM guess: carrier ~");
  Serial.print(shortMean);
  Serial.print("us = 0 (");
  Serial.print(split);
  Serial.print(" slots), ~");
  Serial.print(longMean);
  Serial.print("us = 1 (");
  Serial.print(k - split);
  Serial.println(" slots)");
  Serial.print("bit stream:    ");
  for (size_t j = 0; j < k; j++) {
    const uint16_t h = carriers[j];
    if (h + tol >= shortMean && h <= shortMean + tol) Serial.print('0');
    else if (h + tol >= longMean && h <= longMean + tol) Serial.print('1');
    else Serial.print('?');
    if ((j % 4) == 3) Serial.print(' ');
  }
  Serial.println();
}

// Hint decoder for pulse-distance ("PPM") formats: short carrier pulses
// ("marks") separated by gaps that sit on multiples of a base unit
// (~0.5 ms here); the gap LENGTH carries the symbol. Polarity-agnostic:
// marks are the SHORT pulses, whichever level they sit on. Estimates the
// unit by grid-fitting (candidate units = smallest gaps; the best fits
// the most gaps within a third of a unit), then prints every gap
// quantised to whole units; '?' marks a gap off the unit grid (long
// frame separators, corrupted gaps).
void decodePpm() {
  const uint16_t medH = medianOf(true);
  const uint16_t medL = medianOf(false);
  if (medH == 0 || medL == 0 || medH == medL) return;
  const bool markHigh = medH < medL;
  static uint16_t gaps[BURST_MAX];
  size_t k = 0;
  uint32_t pulseSum = 0;
  size_t i = 0;
  while (i < cleanLen && cleanLevel[i] != markHigh) i++;  // align to the first mark
  for (; i + 1 < cleanLen; i += 2) {
    if (cleanLevel[i] != markHigh || cleanLevel[i + 1] == markHigh) return;  // lost alternation
    gaps[k++] = cleanWidth[i + 1];
    pulseSum += cleanWidth[i];
  }
  if (k < 8) return;
  static uint16_t sortedG[BURST_MAX];
  size_t m = 0;
  for (size_t i = 0; i < k; i++) {
    if (gaps[i] <= 3000) sortedG[m++] = gaps[i];  // grid lives in the short gaps
  }
  if (m < 8) return;
  for (size_t i = 1; i < m; i++) {  // insertion sort, small array
    const uint16_t key = sortedG[i];
    size_t x = i;
    while (x > 0 && sortedG[x - 1] > key) {
      sortedG[x] = sortedG[x - 1];
      x--;
    }
    sortedG[x] = key;
  }
  uint16_t unit = 0;
  size_t bestOn = 0;
  uint32_t bestErr = 0;
  for (size_t c = 0; c < m && c < 8; c++) {  // try the 8 smallest gaps as unit candidates
    const uint16_t u = sortedG[c];
    if (u < 150) continue;  // too small: noise floor
    size_t on = 0;
    uint32_t tot = 0;
    for (size_t i = 0; i < m; i++) {
      const uint16_t n = (sortedG[i] + u / 2) / u;
      if (n == 0) continue;
      int32_t err = static_cast<int32_t>(sortedG[i]) - static_cast<int32_t>(n) * u;
      if (err < 0) err = -err;
      if (err <= u / 3) {
        on++;
        tot += err;
      }
    }
    if (on > bestOn || (on == bestOn && tot < bestErr)) {
      bestOn = on;
      bestErr = tot;
      unit = u;
    }
  }
  if (unit == 0 || bestOn < m / 2) return;  // no convincing unit grid
  Serial.print("pulse-distance guess: marks ~");
  Serial.print(pulseSum / k);
  Serial.print("us ");
  Serial.print(markHigh ? "HIGH" : "LOW");
  Serial.print(", unit ~");
  Serial.print(unit);
  Serial.print("us (");
  Serial.print(bestOn);
  Serial.print('/');
  Serial.print(m);
  Serial.println(" gaps on grid)");
  Serial.print("gap units:            ");
  for (size_t i = 0; i < k; i++) {
    const uint16_t n = (gaps[i] + unit / 2) / unit;
    int32_t err = static_cast<int32_t>(gaps[i]) - static_cast<int32_t>(n) * unit;
    if (err < 0) err = -err;
    if (err <= unit / 3) Serial.print(n);
    else Serial.print('?');
    if ((i % 4) == 3) Serial.print(' ');
  }
  Serial.println();
}

void reportBurst() {
  burstNumber++;
  Serial.print("=== BURST #");
  Serial.print(burstNumber);
  Serial.print(": ");
  Serial.print(burstLen);
  Serial.print(" pulses");
  if (burstTruncated) Serial.print(" (truncated at cap)");
  Serial.println(" ===");

  const size_t shown = burstLen < PRINT_WIDTHS ? burstLen : PRINT_WIDTHS;
  for (size_t i = 0; i < shown; i++) {
    Serial.print(burstLevel[i] ? "H " : "L ");
    Serial.print(burstWidth[i]);
    Serial.print("us  ");
    if ((i % 4) == 3) Serial.println();
  }
  if ((shown % 4) != 0) Serial.println();

  printHistogram();
  cleanBurst();
  printCleaned();
  decodeEv1527();
  decodeSlotPwm();
  decodePpm();
  Serial.println();
}

void finishBurst() {
  if (burstLen >= MIN_BURST_PULSES && millis() >= suppressUntil) {
    reportBurst();
    suppressUntil = millis() + REPORT_COOLDOWN_MS;
  }
  resetBurst();
}

void loop() {
  size_t head;
  noInterrupts();
  head = s_head;
  interrupts();

  while (s_tail != head) {
    const uint16_t w = s_ringWidth[s_tail];
    const bool lvl = s_ringLevel[s_tail];
    s_tail = (s_tail + 1) & (RING_SIZE - 1);

    if (w > GAP_US) {
      finishBurst();
    } else if (burstLen < BURST_MAX) {
      burstWidth[burstLen] = w;
      burstLevel[burstLen] = lvl;
      burstLen++;
    } else {
      burstTruncated = true;  // keep the newest pulses by dropping new ones
    }
  }

  if (s_overflow) {  // ISR lapped us; widths are unreliable, drop everything
    noInterrupts();
    s_overflow = false;
    s_tail = s_head;
    interrupts();
    resetBurst();
  }
}
