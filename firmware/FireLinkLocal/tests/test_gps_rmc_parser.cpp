#include <cassert>
#include <cmath>
#include <cstring>

#include "../GpsRmcParser.h"

void test_valid_rmc_coordinates() {
  char sentence[] = "$GPRMC,123519,A,4807.038,N,01131.000,E,022.4,084.4,230394,003.1,W*6A";
  GpsRmcPosition position = {false, 0.0, 0.0};

  assert(parseGpsRmc(sentence, &position));
  assert(position.hasFix);
  assert(std::fabs(position.latitude - 48.1173) < 0.00001);
  assert(std::fabs(position.longitude - 11.5166667) < 0.00001);
}

void test_void_rmc_clears_fix() {
  char sentence[] = "$GPRMC,123519,V,4807.038,N,01131.000,E,022.4,084.4,230394,003.1,W*7D";
  GpsRmcPosition position = {true, 1.0, 2.0};

  assert(parseGpsRmc(sentence, &position));
  assert(!position.hasFix);
}

void test_bad_checksum_is_rejected() {
  char sentence[] = "$GPRMC,123519,A,4807.038,N,01131.000,E,022.4,084.4,230394,003.1,W*00";
  GpsRmcPosition position = {false, 0.0, 0.0};

  assert(!parseGpsRmc(sentence, &position));
  assert(!position.hasFix);
}

void test_non_hex_checksum_is_rejected() {
  char sentence[] = "$GPRMC,123519,A,4807.038,N,01131.000,E,P22.4,084.4,230394,003.1,W*+A";
  GpsRmcPosition position = {false, 0.0, 0.0};

  assert(!parseGpsRmc(sentence, &position));
}

int main() {
  test_valid_rmc_coordinates();
  test_void_rmc_clears_fix();
  test_bad_checksum_is_rejected();
  test_non_hex_checksum_is_rejected();
}
