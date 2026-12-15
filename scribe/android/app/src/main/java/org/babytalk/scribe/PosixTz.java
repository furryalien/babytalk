package org.babytalk.scribe;

import android.annotation.TargetApi;

import java.time.Instant;
import java.time.LocalDate;
import java.time.ZoneId;
import java.time.ZoneOffset;
import java.time.zone.ZoneOffsetTransitionRule;
import java.time.zone.ZoneRules;
import java.util.Calendar;
import java.util.List;
import java.util.Locale;
import java.util.TimeZone;

/**
 * A POSIX TZ string for the board's C library, from the phone's zone rules:
 * America/Los_Angeles -> "STD8DST,M3.2.0/2,M11.1.0/2". The names are placeholders; the
 * transcript header shows the numeric offset.
 *
 * Android 8+ reads the zone's recurring rules from java.time. Android 7 has no java.time, so
 * there the rules are worked out from the next year's actual changes (see fromTimeZone).
 * Plain Java (no Android calls besides the annotation), so it can be checked on a computer.
 */
final class PosixTz {
    private PosixTz() {}

    /** The phone's current zone. */
    static String current(int sdkInt) {
        return sdkInt >= 26 ? Rules.current() : fromTimeZone(TimeZone.getDefault(), System.currentTimeMillis());
    }

    // POSIX counts hours west of Greenwich: UTC-8 is "8", UTC+5:30 is "-5:30"
    static String offset(int eastSeconds) {
        int s = -eastSeconds;
        String sign = s < 0 ? "-" : "";
        s = Math.abs(s);
        String t = sign + (s / 3600);
        if (s % 3600 != 0) t += String.format(Locale.US, ":%02d", (s / 60) % 60);
        return t;
    }

    static String time(int secs) {
        String t = String.valueOf(secs / 3600);
        if (secs % 3600 != 0) t += String.format(Locale.US, ":%02d", Math.abs(secs / 60) % 60);
        return t;
    }

    // ------------------------------------------------------------------ Android 7: java.util

    /**
     * From the zone's daylight-time changes in the year after {@code nowMs}. Each change becomes
     * "the n-th (or last) weekday of the month" as it falls that year, which is how nearly every
     * zone's rules are written. A rule such as "Sunday on or after the 22nd" may come out as
     * "last Sunday" in some years; the phone can set the clock again.
     */
    static String fromTimeZone(TimeZone tz, long nowMs) {
        int raw = tz.getRawOffset() / 1000;
        if (!tz.useDaylightTime()) return "STD" + offset(tz.getOffset(nowMs) / 1000);
        long on = -1, off = -1;
        final long hour = 3600_000L, end = nowMs + 366L * 24 * hour;
        boolean was = tz.inDaylightTime(new java.util.Date(nowMs));
        for (long t = nowMs + hour; t <= end && (on < 0 || off < 0); t += hour) {
            boolean is = tz.inDaylightTime(new java.util.Date(t));
            if (is == was) continue;
            // the change is in (t - 1 h, t]: narrow it to the second
            long lo = t - hour, hi = t;
            while (hi - lo > 1000) {
                long mid = (lo + hi) / 2;
                if (tz.inDaylightTime(new java.util.Date(mid)) == is) hi = mid; else lo = mid;
            }
            if (is) on = hi; else off = hi;
            was = is;
        }
        if (on < 0 || off < 0) return "STD" + offset(tz.getOffset(nowMs) / 1000);
        int dst = tz.getOffset(on) / 1000;
        StringBuilder sb = new StringBuilder("STD").append(offset(raw)).append("DST");
        if (dst - raw != 3600) sb.append(offset(dst));
        // each change happens at a local wall-clock time as reckoned just before it
        sb.append(',').append(rule(on, raw)).append(',').append(rule(off, dst));
        return sb.toString();
    }

    private static String rule(long utcMs, int offsetBefore) {
        Calendar c = Calendar.getInstance(TimeZone.getTimeZone("UTC"), Locale.US);
        c.setTimeInMillis(utcMs + offsetBefore * 1000L);
        int month = c.get(Calendar.MONTH) + 1, day = c.get(Calendar.DAY_OF_MONTH);
        int len = c.getActualMaximum(Calendar.DAY_OF_MONTH);
        int week = day + 7 > len ? 5 : (day - 1) / 7 + 1;
        int wday = c.get(Calendar.DAY_OF_WEEK) - 1;  // Sunday = 0
        int secs = c.get(Calendar.HOUR_OF_DAY) * 3600 + c.get(Calendar.MINUTE) * 60 + c.get(Calendar.SECOND);
        return "M" + month + "." + week + "." + wday + "/" + time(secs);
    }

    // ------------------------------------------------------------------ Android 8+: java.time

    @TargetApi(26)
    static final class Rules {
        private Rules() {}

        static String current() {
            return of(ZoneId.systemDefault());
        }

        static String of(ZoneId zone) {
            ZoneRules r = zone.getRules();
            Instant now = Instant.now();
            List<ZoneOffsetTransitionRule> rules = r.getTransitionRules();
            if (rules.size() != 2) return "STD" + offset(r.getOffset(now).getTotalSeconds());
            ZoneOffsetTransitionRule on = rules.get(0), off = rules.get(1);
            if (on.getOffsetAfter().getTotalSeconds() < off.getOffsetAfter().getTotalSeconds()) {
                ZoneOffsetTransitionRule t = on;
                on = off;
                off = t;
            }
            // `on` starts daylight time (offsetAfter is the bigger offset)
            ZoneOffset dst = on.getOffsetAfter();
            ZoneOffset std = on.getOffsetBefore();
            StringBuilder sb = new StringBuilder("STD").append(offset(std.getTotalSeconds())).append("DST");
            if (dst.getTotalSeconds() - std.getTotalSeconds() != 3600) sb.append(offset(dst.getTotalSeconds()));
            sb.append(',').append(rule(on, std)).append(',').append(rule(off, std));
            return sb.toString();
        }

        private static String rule(ZoneOffsetTransitionRule t, ZoneOffset std) {
            String date;
            int m = t.getMonth().getValue();
            int d = t.getDayOfMonthIndicator();
            if (t.getDayOfWeek() == null) {  // a fixed date: Jn, n = day of a non-leap year
                date = "J" + LocalDate.of(2023, m, Math.max(1, d)).getDayOfYear();
            } else {
                // Java says "Sunday on or after the 25th"; POSIX says "the last Sunday" (week 5)
                // when that window reaches the month's end, else the n-th
                int len = t.getMonth().length(false);
                int week = d < 0 || d + 6 >= len ? 5 : Math.min(4, (d - 1) / 7 + 1);
                date = "M" + m + "." + week + "." + (t.getDayOfWeek().getValue() % 7);
            }
            // the change happens at a local wall-clock time as reckoned just before it
            int secs = t.getLocalTime().toSecondOfDay() + (t.isMidnightEndOfDay() ? 86400 : 0);
            switch (t.getTimeDefinition()) {
                case UTC:
                    secs += t.getOffsetBefore().getTotalSeconds();
                    break;
                case STANDARD:
                    secs += t.getOffsetBefore().getTotalSeconds() - std.getTotalSeconds();
                    break;
                default:
                    break;
            }
            return date + "/" + time(secs);
        }
    }
}
