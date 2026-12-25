/*
 * This file is part of the libsigrok project.
 *
 * Copyright (C) 2013 Uwe Hermann <uwe@hermann-uwe.de>
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA  02110-1301 USA
 */

#include <check.h>
#include <libsigrok.h>
#include "../libsigrok-internal.h"

struct sr_context *sr_ctx;

static void setup(void)
{
	int ret;

	ret = sr_init(&sr_ctx);
	fail_unless(ret == SR_OK, "sr_init() failed: %d.", ret);
}

static void teardown(void)
{
	int ret;

	ret = sr_exit(sr_ctx);
	fail_unless(ret == SR_OK, "sr_exit() failed: %d.", ret);
}

static void test_samplerate(uint64_t samplerate, const char *expected)
{
	char *s;

	s = sr_samplerate_string(samplerate);
	fail_unless(s != NULL);
	fail_unless(!strcmp(s, expected),
		    "Invalid result for '%s': %s.", expected, s);
	g_free(s);
}

static void test_size(uint64_t size, const char *expected)
{
	char *s;

	s = sr_iec_string_u64(size, "B");
	fail_unless(s != NULL);
	fail_unless(!strcmp(s, expected),
		    "Invalid result for '%s': %s.", expected, s);
	g_free(s);
}

static void test_parse(const char *sizestring, uint64_t expected)
{
	uint64_t size;
	int ret;

	ret = sr_parse_sizestring(sizestring, &size);
	fail_unless(ret == SR_OK, "Error for '%s'.", sizestring);
	fail_unless(size == expected,
		    "Invalid result for '%s': %llu.", sizestring, (u64_t)size);
}

static void test_parse_error(const char *sizestring)
{
	uint64_t size;
	int ret;

	ret = sr_parse_sizestring(sizestring, &size);
	fail_unless(ret != SR_OK, "No error for '%s'.", sizestring);
}

/*
 * Check various inputs for sr_samplerate_string():
 *
 *  - One, two, or three digit results (e.g. 5/55/555 MHz).
 *  - Results which contain commas (e.g. 1.234 / 12.34 / 123.4 kHz).
 *  - Results with zeroes right after the comma (e.g. 1.034 Hz).
 *    See also: http://sigrok.org/bugzilla/show_bug.cgi?id=73
 *  - Results with trailing zeroes, which are dropped (e.g. 1.23 kHz).
 *  - Results with zeroes in the middle (e.g. 1.204 kHz).
 *  - All of the above, but using SR_MHZ() and friends.
 *    See also: http://sigrok.org/bugzilla/show_bug.cgi?id=72
 *
 * All of the above tests are done for the Hz/kHz/MHz/GHz ranges.
 */

START_TEST(test_hz)
{
	test_samplerate(0, "0 Hz");
	test_samplerate(1, "1 Hz");
	test_samplerate(23, "23 Hz");
	test_samplerate(644, "644 Hz");
	test_samplerate(604, "604 Hz");
	test_samplerate(550, "550 Hz");

	/* Again, but now using SR_HZ(). */
	test_samplerate(SR_HZ(0), "0 Hz");
	test_samplerate(SR_HZ(1), "1 Hz");
	test_samplerate(SR_HZ(23), "23 Hz");
	test_samplerate(SR_HZ(644), "644 Hz");
	test_samplerate(SR_HZ(604), "604 Hz");
	test_samplerate(SR_HZ(550), "550 Hz");
}
END_TEST

START_TEST(test_khz)
{
	test_samplerate(1000, "1 kHz");
	test_samplerate(99000, "99 kHz");
	test_samplerate(225000, "225 kHz");
	test_samplerate(1234, "1.234 kHz");
	test_samplerate(12345, "12.345 kHz");
	test_samplerate(123456, "123.456 kHz");
	test_samplerate(1034, "1.034 kHz");
	test_samplerate(1004, "1.004 kHz");
	test_samplerate(1230, "1.23 kHz");

	/* Again, but now using SR_KHZ(). */
	test_samplerate(SR_KHZ(1), "1 kHz");
	test_samplerate(SR_KHZ(99), "99 kHz");
	test_samplerate(SR_KHZ(225), "225 kHz");
	test_samplerate(SR_KHZ(1.234), "1.234 kHz");
	test_samplerate(SR_KHZ(12.345), "12.345 kHz");
	test_samplerate(SR_KHZ(123.456), "123.456 kHz");
	test_samplerate(SR_KHZ(1.204), "1.204 kHz");
	test_samplerate(SR_KHZ(1.034), "1.034 kHz");
	test_samplerate(SR_KHZ(1.004), "1.004 kHz");
	test_samplerate(SR_KHZ(1.230), "1.23 kHz");
}
END_TEST

START_TEST(test_mhz)
{
	test_samplerate(1000000, "1 MHz");
	test_samplerate(28000000, "28 MHz");
	test_samplerate(775000000, "775 MHz");
	test_samplerate(1234567, "1.234567 MHz");
	test_samplerate(12345678, "12.345678 MHz");
	test_samplerate(123456789, "123.456789 MHz");
	test_samplerate(1230007, "1.230007 MHz");
	test_samplerate(1034567, "1.034567 MHz");
	test_samplerate(1000007, "1.000007 MHz");
	test_samplerate(1234000, "1.234 MHz");

	/* Again, but now using SR_MHZ(). */
	test_samplerate(SR_MHZ(1), "1 MHz");
	test_samplerate(SR_MHZ(28), "28 MHz");
	test_samplerate(SR_MHZ(775), "775 MHz");
	test_samplerate(SR_MHZ(1.234567), "1.234567 MHz");
	test_samplerate(SR_MHZ(12.345678), "12.345678 MHz");
	test_samplerate(SR_MHZ(123.456789), "123.456789 MHz");
	test_samplerate(SR_MHZ(1.230007), "1.230007 MHz");
	test_samplerate(SR_MHZ(1.034567), "1.034567 MHz");
	test_samplerate(SR_MHZ(1.000007), "1.000007 MHz");
	test_samplerate(SR_MHZ(1.234000), "1.234 MHz");
}
END_TEST

START_TEST(test_ghz)
{
	/* Note: Numbers > 2^32 need a ULL suffix. */

	test_samplerate(1000000000, "1 GHz");
	test_samplerate(5000000000ULL, "5 GHz");
	test_samplerate(72000000000ULL, "72 GHz");
	test_samplerate(388000000000ULL, "388 GHz");
	test_samplerate(4417594444ULL, "4.417594444 GHz");
	test_samplerate(44175944444ULL, "44.175944444 GHz");
	test_samplerate(441759444441ULL, "441.759444441 GHz");
	test_samplerate(441759000001ULL, "441.759000001 GHz");
	test_samplerate(441050000000ULL, "441.05 GHz");
	test_samplerate(441000000005ULL, "441.000000005 GHz");
	test_samplerate(441500000000ULL, "441.5 GHz");

	/* Again, but now using SR_GHZ(). */
	test_samplerate(SR_GHZ(1), "1 GHz");
	test_samplerate(SR_GHZ(5), "5 GHz");
	test_samplerate(SR_GHZ(72), "72 GHz");
	test_samplerate(SR_GHZ(388), "388 GHz");
	test_samplerate(SR_GHZ(4.417594444), "4.417594444 GHz");
	test_samplerate(SR_GHZ(44.175944444), "44.175944444 GHz");
	test_samplerate(SR_GHZ(441.759444441), "441.759444441 GHz");
	test_samplerate(SR_GHZ(441.759000001), "441.759000001 GHz");
	test_samplerate(SR_GHZ(441.050000000), "441.05 GHz");
	test_samplerate(SR_GHZ(441.000000005), "441.000000005 GHz");
	test_samplerate(SR_GHZ(441.500000000), "441.5 GHz");

	/* Now check the biggest-possible samplerate (2^64 Hz). */
	test_samplerate(18446744073709551615ULL, "18446744073.709551615 GHz");
	test_samplerate(SR_GHZ(18446744073ULL), "18446744073 GHz");
}
END_TEST

/*
 * Check various inputs for sr_iec_string_u64(), whose k, M and G are powers of 1024:
 * whole numbers, and numbers that are rounded to at most three decimals.
 */
START_TEST(test_iec)
{
	test_size(0, "0 B");
	test_size(1, "1 B");
	test_size(1023, "1023 B");

	test_size(1024, "1 kB");
	test_size(SR_KB(16), "16 kB");
	test_size(SR_KB(1023), "1023 kB");
	test_size(1536, "1.5 kB");
	test_size(1088, "1.063 kB");
	test_size(1025, "1.001 kB");
	test_size(SR_MB(1) - 1, "1023.999 kB");

	test_size(SR_MB(1), "1 MB");
	test_size(SR_MB(28), "28 MB");
	test_size(SR_MB(1) + SR_KB(512), "1.5 MB");
	test_size(SR_MB(1) + 1, "1 MB");
	test_size(1234567, "1.177 MB");

	test_size(SR_GB(1), "1 GB");
	test_size(SR_GB(72), "72 GB");
	test_size(SR_GB(2) + SR_MB(256), "2.25 GB");
	test_size(SR_GB(1) + SR_MB(5), "1.005 GB");
	test_size(SR_GB(1) + 1, "1 GB");

	/* Rounding up can reach the next unit. */
	test_size(SR_GB(1) - 1, "1 GB");

	/* Now check the biggest-possible number (2^64 - 1). */
	test_size(18446744073709551615ULL, "17179869184 GB");
}
END_TEST

/*
 * Check various inputs for sr_parse_sizestring(): whole numbers, decimals, strings that
 * must give an error, and whatever sr_samplerate_string() writes.
 */
START_TEST(test_sizestring)
{
	uint64_t x;
	char *s;

	test_parse("644", 644);
	test_parse("644 Hz", 644);
	test_parse("3k", 3000);
	test_parse("3 K", 3000);
	test_parse("25 MHz", 25000000);
	test_parse("16 GHz", 16000000000ULL);

	test_parse("2.5M", 2500000);
	test_parse("2.5 MHz", 2500000);
	test_parse("2.500000 MHz", 2500000);
	test_parse("1.034 kHz", 1034);
	test_parse("0.000249 MHz", 249);
	test_parse("441.000000005 GHz", 441000000005ULL);
	test_parse(".5k", 500);
	test_parse("5.0 Hz", 5);

	/* Not a whole number, or not a number. */
	test_parse_error("1.5 Hz");
	test_parse_error("1.0005 kHz");
	test_parse_error("1. kHz");
	test_parse_error("1.2.3 MHz");
	test_parse_error("2.5 MHz?");
	test_parse_error("fast");

	/* Negative, or too big for 64 bits: the number, the product, or the sum. */
	test_parse_error("-5 Hz");
	test_parse_error("-1");
	test_parse_error("18446744073709551616");
	test_parse_error("99999999999 GHz");
	test_parse_error("18446744073.709551616 GHz");

	/* Numbers of every length: 1, 4, 13, 40, 121, 364, 1093 and so on, and the biggest. */
	for (x = 1; x < 18446744073709551615ULL / 3; x = 3 * x + 1) {
		s = sr_samplerate_string(x);
		test_parse(s, x);
		g_free(s);
	}
	test_parse("18446744073.709551615 GHz", 18446744073709551615ULL);
}
END_TEST

Suite *suite_strutil(void)
{
	Suite *s;
	TCase *tc;

	s = suite_create("strutil");

	tc = tcase_create("sr_samplerate_string");
	tcase_add_checked_fixture(tc, setup, teardown);
	tcase_add_test(tc, test_hz);
	tcase_add_test(tc, test_khz);
	tcase_add_test(tc, test_mhz);
	tcase_add_test(tc, test_ghz);
	suite_add_tcase(s, tc);

	tc = tcase_create("sr_iec_string_u64");
	tcase_add_checked_fixture(tc, setup, teardown);
	tcase_add_test(tc, test_iec);
	suite_add_tcase(s, tc);

	tc = tcase_create("sr_parse_sizestring");
	tcase_add_checked_fixture(tc, setup, teardown);
	tcase_add_test(tc, test_sizestring);
	suite_add_tcase(s, tc);

	return s;
}
