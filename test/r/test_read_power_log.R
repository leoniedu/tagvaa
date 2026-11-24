# Rscript test/r/test_read_power_log.R
# read_power_log() and power_fit() on a dump written by the m6_power firmware.
Sys.setenv(TZ = "UTC")
suppressMessages(source("analysis/read_power_log.R"))

log <- suppressMessages(read_power_log("test/r/fixtures/power_log_sample.csv"))

stopifnot(
  nrow(log) == 9, # the torn row is dropped
  !"torn" %in% log$type,
  identical(log$segment, c(1L, 1L, 1L, 1L, 1L, 1L, 2L, 2L, 2L)),
  attr(log$time, "tzone") == "America/Bahia",
  format(log$time[1], "%Y-%m-%d %H:%M:%S") == "2026-11-25 06:10:29",
  all(diff(as.numeric(log$time[log$segment == 1])) > 0),
  all(diff(as.numeric(log$time[log$segment == 2])) > 0),
  is.numeric(log$ttff_mean_s)
)

fit <- power_fit(log)
ma <- setNames(fit$ma, fit$term)
stopifnot(
  nrow(fit) == 2,
  setequal(fit$term, c("idle", "paddling")),
  all(is.finite(fit$ma)), all(fit$ma > 0),
  abs(ma[["idle"]] - 3) / 3 < 0.2, # fixture made with idle 3 mA, paddling 30 mA
  abs(ma[["paddling"]] - 30) / 30 < 0.2
)

# A dump saved from a serial monitor, with other output around it (review finding).
cap <- suppressMessages(read_power_log("test/r/fixtures/power_log_capture.txt"))
stopifnot(
  nrow(cap) == 9,
  identical(cap$type, log$type),
  identical(cap$battery_mv, log$battery_mv)
)

cat("ok\n")
