#pragma once

#include <math.h>
#include <stdlib.h>
#include <string.h>

struct GpsRmcPosition {
  bool hasFix;
  double latitude;
  double longitude;
};

static inline bool parseGpsCoordinate(const char *value, const char *hemisphere,
                                      bool latitude, double *coordinate) {
  if (value == NULL || hemisphere == NULL || coordinate == NULL ||
      value[0] == '\0' || hemisphere[0] == '\0' || hemisphere[1] != '\0') {
    return false;
  }

  char *end = NULL;
  const double degreesMinutes = strtod(value, &end);
  if (end == value || *end != '\0' || !isfinite(degreesMinutes) || degreesMinutes < 0.0) {
    return false;
  }

  const int degrees = static_cast<int>(degreesMinutes / 100.0);
  const double minutes = degreesMinutes - (degrees * 100.0);
  const int maxDegrees = latitude ? 90 : 180;
  if (minutes < 0.0 || minutes >= 60.0 || degrees > maxDegrees ||
      (degrees == maxDegrees && minutes > 0.0)) {
    return false;
  }

  double decimal = degrees + (minutes / 60.0);
  if (latitude) {
    if (hemisphere[0] == 'S') {
      decimal = -decimal;
    } else if (hemisphere[0] != 'N') {
      return false;
    }
  } else {
    if (hemisphere[0] == 'W') {
      decimal = -decimal;
    } else if (hemisphere[0] != 'E') {
      return false;
    }
  }

  *coordinate = decimal;
  return true;
}

static inline bool parseGpsRmc(char *sentence, GpsRmcPosition *position) {
  if (sentence == NULL || position == NULL || sentence[0] != '$') {
    return false;
  }

  char *star = strchr(sentence, '*');
  if (star == NULL || strlen(star + 1) != 2) {
    return false;
  }
  const char checksumHigh = star[1];
  const char checksumLow = star[2];
  const bool highIsHex = (checksumHigh >= '0' && checksumHigh <= '9') ||
                         (checksumHigh >= 'A' && checksumHigh <= 'F') ||
                         (checksumHigh >= 'a' && checksumHigh <= 'f');
  const bool lowIsHex = (checksumLow >= '0' && checksumLow <= '9') ||
                        (checksumLow >= 'A' && checksumLow <= 'F') ||
                        (checksumLow >= 'a' && checksumLow <= 'f');
  if (!highIsHex || !lowIsHex) {
    return false;
  }

  unsigned char checksum = 0;
  for (char *cursor = sentence + 1; cursor < star; ++cursor) {
    checksum ^= static_cast<unsigned char>(*cursor);
  }

  char *checksumEnd = NULL;
  const unsigned long expected = strtoul(star + 1, &checksumEnd, 16);
  if (checksumEnd != star + 3 || expected != checksum) {
    return false;
  }
  *star = '\0';

  char *fields[7] = {NULL, NULL, NULL, NULL, NULL, NULL, NULL};
  char *cursor = sentence;
  for (int i = 0; i < 7; ++i) {
    fields[i] = cursor;
    char *comma = strchr(cursor, ',');
    if (i < 6) {
      if (comma == NULL) {
        return false;
      }
      *comma = '\0';
      cursor = comma + 1;
    } else if (comma != NULL) {
      *comma = '\0';
    }
  }

  if (strcmp(fields[0], "$GPRMC") != 0 && strcmp(fields[0], "$GNRMC") != 0) {
    return false;
  }

  if (fields[2][0] == 'V' && fields[2][1] == '\0') {
    position->hasFix = false;
    position->latitude = 0.0;
    position->longitude = 0.0;
    return true;
  }
  if (fields[2][0] != 'A' || fields[2][1] != '\0') {
    return false;
  }

  double latitude = 0.0;
  double longitude = 0.0;
  if (!parseGpsCoordinate(fields[3], fields[4], true, &latitude) ||
      !parseGpsCoordinate(fields[5], fields[6], false, &longitude)) {
    return false;
  }

  position->hasFix = true;
  position->latitude = latitude;
  position->longitude = longitude;
  return true;
}
