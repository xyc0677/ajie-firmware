#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
enum { PMU_CHARGE_UNKNOWN = 0, PMU_CHARGE_NOT_CHARGING = 1, PMU_CHARGE_CHARGING = 2, PMU_CHARGE_FULL_INFERRED = 3 };
#define PMU_STATUS_CHARGING_ACTIVE (1u << 3)
typedef struct { bool status_ok, time_ok; uint16_t battery_mv; uint16_t soc_permille; uint8_t charge_state; uint32_t flags; uint32_t unix_sec; uint8_t time_synced; } pmu_snapshot_t;
bool read_pico_pmu_ready(void);
const pmu_snapshot_t* read_pico_pmu_get(void);
esp_err_t read_pico_pmu_refresh(void);
esp_err_t read_pico_pmu_poll(void);
void read_pico_pmu_drain_events(void);
