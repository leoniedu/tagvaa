# Read the flash log of the m6_power firmware (USB serial "dump") and estimate the
# mean current in each mode.
#
# Usage:
#   source("analysis/read_power_log.R")
#   log <- read_power_log("experiments/power_run2_2026-12-01.csv")
#   power_fit(log)
#
# One row per record: window (10 or 60 min), boot, clear, low_battery. Torn records
# (battery died mid-write) are dropped. `segment` counts boots; `time` comes from the
# GNSS UTC in each segment (utc_s - uptime_s), also for rows written before the first fix.

library(tidyverse)

# Battery % from open-circuit voltage, the firmware's table (Meshtastic, WisMesh Tag).
ocv_mv <- c(4160, 4020, 3940, 3870, 3810, 3760, 3740, 3720, 3680, 3620, 2990)
ocv_pct <- seq(100, 0, by = -10)
battery_capacity_mah <- 1000

battery_pct <- function(mv) {
  approx(rev(ocv_mv), rev(ocv_pct), xout = mv, rule = 2, ties = "ordered")$y
}

record_types <- c("window", "boot", "clear", "low_battery", "torn")

read_power_log <- function(path) {
  # Keep the CSV header and record rows only: a capture from a serial monitor also has
  # "#" lines and other output around the dump.
  lines <- read_lines(path)
  header <- str_subset(lines, "^type,uptime_s,")[1]
  rows <- str_subset(lines, str_c("^(", str_c(record_types, collapse = "|"), "),"))
  raw <- read_csv(I(c(header, rows)), show_col_types = FALSE, col_types = cols(type = "c", .default = "d"))
  torn <- sum(raw$type == "torn")
  if (torn > 0) message(torn, " torn record(s) dropped")
  raw |>
    filter(type != "torn") |>
    mutate(segment = cumsum(type == "boot" | row_number() == 1L)) |>
    group_by(segment) |>
    mutate(
      offset = first(utc_s[utc_s > 0] - uptime_s[utc_s > 0]),
      time = as.POSIXct(uptime_s + offset, origin = "1970-01-01", tz = "America/Bahia")
    ) |>
    ungroup() |>
    mutate(segment = as.integer(segment), battery_pct = battery_pct(battery_mv)) |>
    select(-offset)
}

# Mean current (mA) in idle and paddling, from the battery used since the first record
# against the cumulative hours in each mode (cumulative, so ADC rounding doesn't add up).
power_fit <- function(log, capacity_mah = battery_capacity_mah) {
  start_pct <- log$battery_pct[1]
  win <- log |>
    filter(type == "window") |>
    mutate(
      paddle_h = (paddle_strokes_s + paddle_anchor_s) / 3600,
      idle_h = window_s / 3600 - paddle_h,
      used_mah = (start_pct - battery_pct) * capacity_mah / 100,
      cum_idle_h = cumsum(idle_h),
      cum_paddle_h = cumsum(paddle_h)
    )
  m <- lm(used_mah ~ 0 + cum_idle_h + cum_paddle_h, data = win)
  tibble(term = c("idle", "paddling"), ma = unname(coef(m)))
}
