import hashlib
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

from tools import builder as build, flasher

ROOT = Path(__file__).resolve().parents[1]
C_DIR = ROOT / "firmware" / "c"
SRC_DIR = C_DIR / "src"
INCLUDE_DIR = C_DIR / "include"


def src(name):
    return next(SRC_DIR.rglob(name))


def header(name):
    return next(INCLUDE_DIR.rglob(name))


def include_flags():
    dirs = [INCLUDE_DIR, *sorted(p for p in INCLUDE_DIR.rglob("*") if p.is_dir())]
    return [f"-I{d}" for d in dirs]


CALIBRATION_PAGE_START = 0x0800FE00


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def _toolchain_available():
    try:
        build.find_toolchain()
        return True
    except RuntimeError:
        return False


class CLogicHostTests(unittest.TestCase):
    @unittest.skipUnless(shutil.which("gcc"), "host gcc required for C logic test")
    def test_ir_settings_math_codec_host_tests(self):
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / "test_c_core"
            cmd = [
                "gcc", "-std=c11", "-Wall", "-Wextra", "-Werror",
                *include_flags(),
                str(ROOT / "tests" / "c" / "test_c_core.c"),
                str(src("nec_decode.c")),
                str(src("ir_decode.c")),
                str(src("math.c")),
                str(src("settings.c")),
                str(src("dht_decode.c")),
                str(src("onewire.c")),
                str(src("ui_text.c")),
                str(src("pc_codec.c")),
                str(src("crc.c")),
                "-o", str(exe),
            ]
            subprocess.run(cmd, check=True, capture_output=True, text=True)
            result = subprocess.run([str(exe)], check=True, capture_output=True, text=True)
            self.assertIn("all C core tests passed", result.stdout)

    @unittest.skipUnless(shutil.which("gcc"), "host gcc required for PC-link host test")
    def test_pc_link_handlers_and_results_host_tests(self):
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / "test_pc_link"
            cmd = [
                "gcc", "-std=c11", "-Wall", "-Wextra", "-Werror",
                *include_flags(),
                str(ROOT / "tests" / "c" / "test_pc_link.c"),
                str(src("pc_link.c")),
                str(src("pc_codec.c")),
                str(src("settings.c")),
                str(src("crc.c")),
                "-o", str(exe),
            ]
            subprocess.run(cmd, check=True, capture_output=True, text=True)
            result = subprocess.run([str(exe)], check=True, capture_output=True, text=True)
            self.assertIn("all PC-link tests passed", result.stdout)

@unittest.skipUnless(_toolchain_available(), "Clang/LLD ARM toolchain required")
class CFirmwareBuildTests(unittest.TestCase):
    def test_single_profile_no_full_flash_or_hash_allowlist(self):
        self.assertFalse((ROOT / "firmware" / "c" / "lcrp1_full.ld").exists())
        for path in (header("config.h"), src("storage.c"), src("calibration.c"),
                     src("menu.c")):
            self.assertNotIn("OPENLCR_FULL_FLASH", path.read_text(encoding="utf-8"))
        makefile = (ROOT / "Makefile").read_text(encoding="utf-8")
        self.assertNotIn("full-flash", makefile)
        self.assertNotIn("--full-flash", makefile)
        flash_src = (ROOT / "tools" / "flasher.py").read_text(encoding="utf-8")
        self.assertNotIn("FIRMWARE_SHA256", flash_src)
        self.assertNotIn("FULL_FLASH_SHA256", flash_src)
        self.assertNotIn("--full-flash", flash_src)
        self.assertFalse(hasattr(flasher, "FIRMWARE_SHA256"))
        self.assertFalse(hasattr(flasher, "FULL_FLASH_SHA256"))
        self.assertNotIn("full_flash", (ROOT / "tools" / "builder.py").read_text(encoding="utf-8"))

    def test_build_is_reproducible_and_valid(self):
        with tempfile.TemporaryDirectory() as tmp:
            out_dir = Path(tmp) / "build"
            raw, elf_path = build.build(out_dir, build_date="Dec 21 2026")
            elf = elf_path.read_bytes()
            raw_again, _ = build.build(Path(tmp) / "build-again",
                                       build_date="Dec 21 2026")
            self.assertEqual(raw, raw_again)
            self.assertGreater(len(raw), 48 * 4)
            self.assertIn(b"OpenLCR v1.2.0", raw)
            self.assertNotIn(b"Stock UI", raw)
            self.assertIn(b"Created by", raw)
            self.assertIn(b"Lefteris Garyfalakis", raw)
            self.assertIn(b"GitHub: @lefterisgar", raw)
            self.assertIn(b"Built:", raw)
            # Newer Clang converts the date to ISO form at compile time, so the
            # source text need not appear; a different date must change the image.
            other, _ = build.build(Path(tmp) / "build-other", build_date="Jan 02 2027")
            self.assertNotEqual(raw, other)
            for item in (b"NPN Transistor", b"PNP Transistor", b"JFET", b"MOSFET",
                         b"IGBT", b"N-channel", b"P-channel", b"Dual Diode",
                         b"Dual Resistors", b"Thyristor SCR", b"Thyristor TRIAC",
                         b"Measuring...", b"Power off in"):
                self.assertIn(item, raw)
            for old in (b"Averaging", b"Modules", b"Extras", b"Test mode",
                        b"Field-Effect", b"Tube(", b"JEFT", b"Transistor(NPN)",
                        b"Thyristor(one way)", b"Two diode", b"Two Resistance",
                        b"Test-In-Process", b"Please pull out", b"short connector",
                        b"s power off in", b"Backlight", b"Continuity thresh",
                        b"Not available yet", b"Waiting...", b"TEST:Yes ZENER:No"):
                self.assertNotIn(old, raw)
            for item in (b"Tools", b"Measurements", b"Settings", b"Continuity", b"Threshold",
                         b"Buzzer", b"Auto-off",
                         b"Diagnostics", b"Restore defaults", b"About", b"1-Wire",
                         b"TEST:OK ZENER:Next", b"TEST:OK ZENER:Back",
                         b"Reset all data?", b"Scale:", b"T21:", b"T20:",
                         b"T10:", b"30s", b"60s", b"120s", b"300s",
                         b"Off", b"On", b"Built:"):
                self.assertIn(item, raw)
            for item in (b"IR Info", b"Protocol:", b"Bits:", b"Frames:", b"Errors:",
                         b"Lead us:", b"Bit us:", b"NEC", b"NEC Repeat", b"Samsung",
                         b"Sony 12", b"Sony 15", b"Sony 20", b"RC5", b"RC6",
                         b"IR History", b"Repeat frame", b"No frame yet",
                         b"Decode failed", b"MODE: Next"):
                self.assertIn(item, raw)
            for item in (b"Live R", b"Pot", b"DHT11", b"DHT22", b"5 \x7f",
                         b"10 \x7f", b"50 \x7f", b"100 \x7f", b"HOLD", b"LIVE",
                         b"TEST: Hold/Resume", b"OPEN", b"Continuity",
                         b"Threshold:", b"Total:", b"Pos:",
                         b"Humidity:", b"Temp:", b"Detecting pinout...",
                         b"No response", b"Checksum err", b"TEST: Recheck",
                         b"Potentiometer", b"DHT Info", b"Pot Info",
                         b"ZENER:Back", b"TEST:Hold ZENER:Info",
                         b"Track:", b"Span:",
                         b"Mis:", b"Turn wiper", b"WIPER",
                         b"Frames/Err:", b"Capacitor", b"Resistor"):
                self.assertIn(item, raw)
            self.assertNotIn(b"OHM", raw)
            self.assertNotIn(b"KOHM", raw)
            self.assertNotIn(b"MOHM", raw)
            self.assertIn(b"Keep sockets open", raw)
            self.assertIn(b"Calibrating...", raw)
            self.assertIn(b"Done", raw)
            self.assertIn(b"Failed", raw)
            self.assertNotIn(b"Calibration page", raw)
            self.assertNotIn(b"MODE: Skip", raw)
            self.assertNotIn(b"Calibrated", raw)
            self.assertNotIn(b"Calibration failed", raw)
            self.assertNotIn(b"Using defaults", raw)
            self.assertNotIn(b"Remove all parts", raw)
            self.assertNotIn(b"Keeping previous", raw)
            self.assertNotIn(b"Saved", raw)
            self.assertNotIn(b"TEST:Recal", raw)
            self.assertIn(b"TEST: Measure", raw)
            self.assertIn(b"Zener Diode", raw)
            self.assertIn(b"Vz:", raw)
            self.assertIn(b"No frame yet", raw)
            self.assertNotIn(b"Voltage Regulator", raw)
            self.assertNotIn(b"Vext:", raw)
            self.assertNotIn(b"Calibration done", raw)
            self.assertNotIn(b"from sockets 1 2 3", raw)
            self.assertIn(b"Low power", raw)
            self.assertLessEqual(build.BASE + len(raw), build.APP_LIMIT)
            self.assertNotIn(b"Check Pin", raw)
            self.assertNotIn(b"cal:valid", raw)
            self.assertLessEqual(build.BASE + len(raw), CALIBRATION_PAGE_START)

            vectors = list(struct.unpack_from("<48I", raw, 0))
            self.assertEqual(vectors[0], build.MSP_TOP)
            self.assertEqual(vectors[1] & 1, 1)
            for slot, vector in enumerate(vectors):
                if slot == 0:
                    continue
                self.assertNotEqual(vector, 0)
                self.assertEqual(vector & 1, 1)
                self.assertGreaterEqual(vector & ~1, build.BASE + 48 * 4)
                self.assertLess(vector & ~1, build.BASE + len(raw))

            self.assertTrue(elf.startswith(b"\x7fELF\x01\x01\x01"))
            e_type, e_machine, _, e_entry = struct.unpack_from("<HHII", elf, 16)
            self.assertEqual((e_type, e_machine, e_entry), (2, 40, vectors[1]))

    def test_configuration_ir_and_settings(self):
        config = header("config.h").read_text(encoding="utf-8")
        strings = header("ui_strings.h").read_text(encoding="utf-8")
        menu = src("menu.c").read_text(encoding="utf-8")
        main = src("main.c").read_text(encoding="utf-8")
        render = src("render.c").read_text(encoding="utf-8")
        ir_c = src("ir.c").read_text(encoding="utf-8")
        decode_c = src("ir_decode.c").read_text(encoding="utf-8")
        settings = src("settings.c").read_text(encoding="utf-8")
        storage = src("storage.c").read_text(encoding="utf-8")
        self.assertIn("#define OPENLCR_VERSION_MAJOR    1", config)
        self.assertIn("#define OPENLCR_VERSION_MINOR    2", config)
        self.assertIn("#define OPENLCR_VERSION_PATCH    0", config)
        self.assertIn("#define OPENLCR_VERSION          OPENLCR_VERSION_STR", config)
        self.assertIn("#define OPENLCR_BUILD_DATE       __DATE__", config)
        self.assertNotIn("OPENLCR_STOCK_BASELINE", config)
        self.assertNotIn("OPENLCR_LANG", config)
        self.assertNotIn("i18n", config)
        self.assertFalse((ROOT / "firmware" / "c" / "lang").exists())
        self.assertFalse((ROOT / "firmware" / "c" / "include" / "ui" / "i18n.h").exists())
        self.assertNotIn("LCR_TR", strings)
        self.assertNotIn("Backlight", strings)
        self.assertNotIn("STR_PLACEHOLDER", strings)
        self.assertIn('#define STR_MENU_HINT "TEST:OK ZENER:Next"', strings)
        self.assertIn('#define STR_DETAIL_HINT "TEST:OK ZENER:Back"', strings)
        self.assertNotIn("STR_CAL_HINT", strings)
        self.assertNotIn("STR_HINT_NO_YES", strings)
        self.assertIn('#define STR_CONFIRM_RESET "Reset all data?"', strings)
        self.assertIn('#define STR_IR_DECODE_FAILED "Decode failed"', strings)
        self.assertIn('#define STR_IR_RC6 "RC6"', strings)
        self.assertIn('#define STR_IR_HISTORY "IR History"', strings)
        self.assertIn('#define STR_MANUAL_HINT "TEST: Hold/Resume"', strings)
        self.assertIn('#define STR_DHT_DETECTING "Detecting pinout..."', strings)
        self.assertIn('#define STR_TEST_DHT "DHT"', strings)
        self.assertIn('#define STR_TEST_ONEWIRE "1-Wire"', strings)
        self.assertIn('#define STR_DHT_RECHECK_HINT "TEST: Recheck"', strings)
        self.assertIn('#define STR_MANUAL_THRESH "Threshold:"', strings)
        self.assertNotIn("STR_MENU_THRESHOLD", strings)
        self.assertNotIn("STR_MENU_EXTRAS", strings)
        self.assertIn('#define STR_CONTINUITY "Continuity"', strings)
        self.assertIn('#define STR_KEEP_OPEN "Keep sockets open"', strings)
        self.assertIn('#define STR_CAL_RUNNING "Calibrating..."', strings)
        self.assertIn('#define STR_CAL_DONE "Done"', strings)
        self.assertIn('#define STR_CAL_FAILED "Failed"', strings)
        self.assertNotIn("STR_CALIBRATED", strings)
        self.assertNotIn("STR_USING_DEFAULTS", strings)
        self.assertNotIn("STR_CAL_PAGE", strings)
        self.assertNotIn("STR_MODE_SKIP", strings)
        self.assertNotIn("STR_CAL_KEPT", strings)
        self.assertNotIn("STR_MENU_CALIBRATION", strings)
        self.assertNotIn("Remove all parts", strings)
        self.assertIn('#define STR_AUTO_300S "300s"', strings)
        self.assertIn('#define STR_HOLD_INFO_HINT "TEST:Hold ZENER:Info"', strings)
        self.assertIn('#define STR_CAPACITANCE "Capacitor"', strings)
        self.assertIn('#define STR_RESISTANCE "Resistor"', strings)
        self.assertIn('#define STR_POT_TURN "Turn wiper"', strings)
        self.assertIn('#define STR_POT_WIPER "WIPER"', strings)
        self.assertNotIn("STR_AVG_", strings)
        self.assertNotIn("STR_MENU_AVERAGING", strings)
        self.assertNotIn("STR_DHT_PINOUT", strings)
        self.assertNotIn("STR_DHT_WAIT", strings)
        self.assertIn("format_iso_date", menu)
        # IR: tolerant NEC, preserved info, RC6 + history, multi-page MODE cycling.
        self.assertIn("#define IR_MAX_INTERVALS 160U", header("ir_decode.h").read_text(encoding="utf-8"))
        self.assertIn("decode_nec_tolerant", decode_c)
        self.assertIn("decode_rc6", decode_c)
        self.assertIn("IR_PROTO_RC6", header("ir_decode.h").read_text(encoding="utf-8"))
        self.assertIn("in_range(lead_mark, 7500U, 10500U)", decode_c)
        self.assertIn("for (uint32_t bit = 0U; bit < 8U; ++bit)", decode_c)
        self.assertIn("if (ok) {", ir_c)
        self.assertIn("g_info.have = 1U; /* a complete capture was attempted */", ir_c)
        self.assertLess(ir_c.index("if (ok) {"), ir_c.index("g_info.protocol = decoded.protocol"))
        self.assertIn("g_info.errors++;", ir_c)
        self.assertIn("ir_get_history", ir_c + header("ir.h").read_text(encoding="utf-8"))
        self.assertIn("ui_draw_ir_history", main + render)
        self.assertIn("info->have == 0U", render)
        self.assertIn("STR_IR_DECODE_FAILED", render)
        self.assertIn("ir_protocol_text", render)
        self.assertIn("STR_IR_NEC_REPEAT", render)
        self.assertIn("STR_IR_REPEAT_FRAME", render)
        self.assertIn("STR_IR_HISTORY", render)
        self.assertIn("ir_advance_screen", main)
        self.assertIn("IR_SCREEN_HISTORY", main)
        self.assertIn("lcr_beep_schedule(30U)", main)
        self.assertIn("decoded.repeat == 0U && settings_const()->buzzer_on != 0U", main)
        # IR duplicate suppression: one filter before info/history/beep updates.
        self.assertIn("IR_POLL_DUPLICATE", header("ir.h").read_text(encoding="utf-8"))
        self.assertIn("#define IR_DUPLICATE_WINDOW_TICKS 30U", ir_c)
        self.assertIn("static bool same_frame(const ir_decoded_t *decoded)", ir_c)
        self.assertLess(ir_c.index("if (duplicate) {"), ir_c.index("g_info.frames++;"))
        self.assertIn("poll == IR_POLL_DUPLICATE || poll == IR_POLL_REARM", main)
        self.assertIn("g_menu_switch_state = input_ir_switch_high() ? 1U : 0U;", main)
        self.assertIn("(input_ir_switch_high() ? 1U : 0U) != g_menu_switch_state", main)
        self.assertNotIn("suspend_auto_off", main)
        # Settings payload (8 bytes) with compact v3 layout.
        # PC-link hardware regressions: IRQ28 RX ring, pin-mux re-init, and
        # result descriptor terminator must not regress.
        board = src("board.c").read_text(encoding="utf-8")
        startup = src("startup.c").read_text(encoding="utf-8")
        pc_link = src("pc_link.c").read_text(encoding="utf-8")
        self.assertIn("irq28_usart1_handler", board + startup)
        self.assertIn("REG32(NVIC_ISER_BASE) = (1UL << 28);", board)
        self.assertIn("0x202c", board)  # UE|TE|RE|RXNEIE
        self.assertIn("UART_RX_RING_SIZE 128U", board)
        self.assertIn("LCR_PA10_AF", board)
        self.assertIn("lcr_uart_shutdown", board + main)
        self.assertIn("NVIC_ICER_BASE", board)
        self.assertIn("RCC_APB2ENR &= ~RCC_APB2_USART1;", board)
        self.assertIn("RCC_APB2_MASK         0x0000009dUL", header("regs.h").read_text(encoding="utf-8"))
        self.assertIn("uint32_t ipr = REG32(NVIC_IPR_BASE + 28UL);", board)
        self.assertIn("#if OPENLCR_FEATURE_SERIAL_DIAG\n    lcr_uart_init(LCR_UART_BAUD);\n#endif", board)
        self.assertNotIn("inputs_set_pc_mode", src("inputs.c").read_text(encoding="utf-8") + header("inputs.h").read_text(encoding="utf-8") + main)
        self.assertIn("while (spec[0] != 0U)", pc_link)
        self.assertIn("pc_link_app_function_start", pc_link + main + header("pc_link.h").read_text(encoding="utf-8"))
        self.assertNotIn("pc_link_ops_t", pc_link + main + header("pc_link.h").read_text(encoding="utf-8"))
        self.assertNotIn("get_busy", pc_link)
        self.assertIn("_Static_assert(sizeof(measure_state_t) == 236U", pc_link)
        self.assertIn("_Static_assert(sizeof(ir_decoded_t) == 20U", pc_link)
        self.assertNotIn("pc_link_result_ready", pc_link + header("pc_link.h").read_text(encoding="utf-8"))
        self.assertNotIn("__attribute__((noinline)) __attribute__((noinline))", pc_link)
        ir_h = header("ir.h").read_text(encoding="utf-8")
        self.assertIn("_Static_assert(sizeof(ir_history_entry_t) == 5U", src("ir.c").read_text(encoding="utf-8"))
        hist = ir_h.split("typedef struct __attribute__((packed)) {", 1)[1].split("}", 1)[0]
        self.assertLess(hist.index("uint8_t protocol"), hist.index("uint16_t address"))
        self.assertLess(hist.index("uint16_t address"), hist.index("uint16_t command"))
        self.assertIn("SETTINGS_PAYLOAD_SIZE 8U", header("settings.h").read_text(encoding="utf-8"))
        self.assertNotIn("settings_deserialize_v1", settings)
        self.assertIn("OPENLCR_ZENER_SAMPLES", main)
        self.assertIn("STORAGE_RECORD_MAGIC", header("storage.h").read_text(encoding="utf-8"))
        self.assertIn("RECORD_VERSION 4UL", storage)
        self.assertIn("RECORD_SIZE 48UL", storage)
        self.assertIn("RECORD_PAYLOAD_LEN 32UL", storage)
        self.assertNotIn("settings_step_test_mode", settings)
        self.assertNotIn("g_settings.test_mode", settings)
        self.assertNotIn("test_mode", settings)
        self.assertNotIn("SETTINGS_TEST", settings + header("settings.h").read_text(encoding="utf-8"))
        self.assertNotIn("averaging", settings + header("settings.h").read_text(encoding="utf-8"))
        self.assertIn("settings_step_continuity", settings)
        self.assertIn("OPENLCR_ZENER_SAMPLES", header("config.h").read_text(encoding="utf-8"))
        self.assertIn("OPENLCR_MANUAL_AVG_CYCLES", header("config.h").read_text(encoding="utf-8"))
        self.assertIn("settings_continuity_ohms", settings)

    def test_manual_dht_and_menu_controls(self):
        menu = src("menu.c").read_text(encoding="utf-8")
        menu_h = header("menu.h").read_text(encoding="utf-8")
        main = src("main.c").read_text(encoding="utf-8")
        render = src("render.c").read_text(encoding="utf-8")
        lcd = src("lcd.c").read_text(encoding="utf-8")
        board = src("board.c").read_text(encoding="utf-8")
        regs = header("regs.h").read_text(encoding="utf-8")
        measure = src("measure.c").read_text(encoding="utf-8")
        extra = src("measure_extra.c").read_text(encoding="utf-8")
        settings = src("settings.c").read_text(encoding="utf-8")
        storage = src("storage.c").read_text(encoding="utf-8")
        manual = src("manual.c").read_text(encoding="utf-8")
        calibration = src("calibration.c").read_text(encoding="utf-8")
        dht = src("dht.c").read_text(encoding="utf-8")
        for item in ("STR_MENU_MEASUREMENTS", "STR_MENU_SETTINGS", "STR_MANUAL_THRESH",
                     "STR_CONTINUITY", "STR_MENU_BUZZER", "STR_MENU_AUTO_OFF",
                     "STR_MENU_DIAGNOSTICS", "STR_MENU_DEFAULTS", "STR_MENU_ABOUT",
                     "STR_CONFIRM_RESET",
                     "STR_DIAG_SCALE", "STR_ABOUT_AUTHOR", "STR_ABOUT_GITHUB",
                     "STR_ABOUT_BUILT", "STR_TEST_LIVER",
                     "STR_TEST_DHT", "STR_POT_TITLE",
                     "STR_CONT_5", "STR_CONT_10", "STR_CONT_50", "STR_CONT_100"):
            self.assertIn(item, menu)
        self.assertNotIn("STR_PLACEHOLDER", menu)
        self.assertNotIn("draw_placeholder", menu)
        self.assertNotIn("STR_OPEN_HINT", menu)
        self.assertIn("STR_MENU_HINT", menu)
        self.assertNotIn("text_at(4U, 4U, title, MENU_FG, MENU_BG);", menu)
        self.assertIn("case ITEM_MEASUREMENTS:", menu)
        enum_block = menu.split("/* List order; must match kMenuItems[]. */", 1)[1].split("};", 1)[0]
        self.assertEqual(
            re.findall(r"\bITEM_[A-Z_]+\b", enum_block),
            ["ITEM_MEASUREMENTS", "ITEM_PC_MODE",
             "ITEM_DIAGNOSTICS", "ITEM_SETTINGS", "ITEM_ABOUT", "ITEM_COUNT"],
        )
        items_block = menu.split(
            "static const char *const kMenuItems[ITEM_COUNT] = {", 1
        )[1].split("};", 1)[0]
        self.assertEqual(
            re.findall(r"STR_[A-Z0-9_]+", items_block),
            ["STR_MENU_MEASUREMENTS", "STR_PC_MODE",
             "STR_MENU_DIAGNOSTICS", "STR_MENU_SETTINGS", "STR_MENU_ABOUT"],
        )
        settings_enum = menu.split(
            "/* Settings submenu order; must match kSettingItems[]. */", 1
        )[1].split("};", 1)[0]
        self.assertEqual(
            re.findall(r"\bSETTING_[A-Z_]+\b", settings_enum),
            ["SETTING_THRESH", "SETTING_BUZZER", "SETTING_AUTO_OFF",
             "SETTING_DEFAULTS", "SETTING_COUNT"],
        )
        settings_block = menu.split(
            "static const char *const kSettingItems[SETTING_COUNT] = {", 1
        )[1].split("};", 1)[0]
        self.assertEqual(
            re.findall(r"STR_[A-Z0-9_]+", settings_block),
            ["STR_MANUAL_THRESH", "STR_MENU_BUZZER", "STR_MENU_AUTO_OFF",
             "STR_MENU_DEFAULTS"],
        )
        measurement_block = menu.split(
            "static const char *const kMeasurementItems[MEASUREMENT_COUNT] = {", 1
        )[1].split("};", 1)[0]
        self.assertEqual(
            re.findall(r"STR_[A-Z0-9_]+", measurement_block),
            ["STR_CONTINUITY", "STR_TEST_LIVER", "STR_POT_TITLE",
             "STR_TEST_DHT", "STR_TEST_ONEWIRE"],
        )
        self.assertIn(
            '_Static_assert((uint8_t)MANUAL_MODE_CONTINUITY == 1U\n'
            '               && (uint8_t)MANUAL_MODE_ONEWIRE == MEASUREMENT_COUNT,\n'
            '               "measurement menu order must match manual_mode_t");',
            menu,
        )
        self.assertIn(
            "g_open_mode = (uint8_t)(g_sub_sel + (uint8_t)MANUAL_MODE_CONTINUITY);",
            menu,
        )
        self.assertNotIn("kManualModes", menu)
        self.assertIn("if (input_ir_switch_high()) {\n                return MENU_RESULT_EXIT;", menu)
        self.assertIn("open_submenu(SCREEN_MEASUREMENTS, STR_MENU_MEASUREMENTS);", menu)
        self.assertIn("open_submenu(SCREEN_SETTINGS, STR_MENU_SETTINGS);", menu)
        self.assertIn("draw_title_only(STR_MENU_TITLE);\n    draw_list_rows();", menu)
        self.assertIn("ui_draw_header(title);", menu)
        self.assertIn("draw_page(STR_MENU_DIAGNOSTICS);", menu)
        self.assertIn("draw_page(STR_MENU_ABOUT);", menu)
        self.assertIn("draw_page(STR_MENU_DEFAULTS);", menu)
        self.assertIn("draw_hint(true);", menu)
        self.assertIn("draw_hint(false);", menu)
        self.assertIn("ui_draw_text_centered(4U, title, MENU_FG);", menu)
        self.assertIn("ui_draw_text_centered(114U, hint, MENU_FG);", menu)
        self.assertIn("text_at(HINT_SUFFIX_X, 114U, hint + HINT_PREFIX_CELLS, MENU_FG, MENU_BG);", menu)
        self.assertEqual(menu.count("screen_begin();"), 1)
        self.assertEqual(menu.count("clear_body();"), 3)
        self.assertNotIn("ui_draw_text_centered(114U, STR_DETAIL_HINT", menu)
        self.assertNotIn("draw_title_divider", menu)
        self.assertNotIn("STR_HINT_NO_YES", menu)
        self.assertNotIn("STR_MENU_EXTRAS", menu + menu_h)
        for fn in ("settings_toggle_buzzer",
                   "settings_step_auto_off", "settings_step_continuity",
                   "settings_reset_defaults", "storage_save_all",
                   "MENU_RESULT_OPEN",
                   "menu_open_mode", "draw_list_rows", "format_iso_date",
                   "menu_tick_5ms", "g_nav_repeat", "draw_battery_icon",
                   "kMeasurementItems[MEASUREMENT_COUNT]",
                   "SCREEN_MEASUREMENTS", "SCREEN_SETTINGS", "ITEM_MEASUREMENTS",
                   "ITEM_SETTINGS", "g_sub_sel", "draw_title_only",
                   "open_submenu", "setting_test_short", "back_to_settings",
                   "advance_current", "submenu_count"):
            self.assertIn(fn, menu + menu_h)
        for gone in ("SCREEN_EXTRAS", "ITEM_EXTRAS", "kModeChoices",
                     "kModeValues", "draw_choice_detail", "draw_choice_rows",
                     "advance_choice", "g_choice_sel",
                     "SCREEN_CALIBRATION", "ITEM_CALIBRATION",
                     "draw_calibration_detail",
                     "STR_MENU_CALIBRATION", "STR_CAL_HINT"):
            self.assertNotIn(gone, menu + menu_h)
        self.assertNotIn("SCREEN_MODULES", menu)
        self.assertNotIn("SCREEN_TEST_MODE", menu)
        # Manual functions: transient open/stop, hold, averaging, relay, DHT.
        for fn in ("manual_mode_active", "manual_start", "manual_service",
                   "manual_toggle_hold", "manual_stop", "manual_request_redraw",
                   "parse_pairs",
                   "accumulate_sample", "service_dht", "frontend_enable",
                   "frontend_release", "manual_handle_mode_short",
                   "pot_screen_update", "pot_info_screen_update",
                   "resistance_screen_update", "dht_info_screen_update"):
            self.assertIn(fn, manual + header("manual.h").read_text(encoding="utf-8"))
        self.assertIn("dht_power_on", manual + dht)
        self.assertIn("dht_power_off", manual + dht)
        self.assertIn("dht_read", manual + dht)
        self.assertIn("dht_elapsed", dht)
        # DHT pinout autodetection: all six VDD/DATA/GND permutations, cached
        # last mapping first, off delay between candidates, detected pin line.
        self.assertIn("DHT_PINOUT_CANDIDATES 6U", header("dht.h").read_text(encoding="utf-8"))
        self.assertIn("dht_pinout_candidate", dht)
        for mapping in ("{0U, 1U, 2U}", "{1U, 2U, 0U}", "{2U, 1U, 0U}",
                        "{0U, 2U, 1U}", "{1U, 0U, 2U}", "{2U, 0U, 1U}"):
            self.assertIn(mapping, dht)
        probe_c = src("probe.c")
        probe_h = header("probe.h")
        for table in ("kProbeDriveA[3]", "kProbeDriveB[3]", "kProbeSense[3]"):
            self.assertIn(table, probe_c.read_text(encoding="utf-8") + probe_h.read_text(encoding="utf-8"))
        for table in ("kProbeDriveA[", "kProbeDriveB[", "kProbeSense["):
            self.assertIn(table, dht)
        self.assertIn("kSenseMask[3]", dht)
        self.assertIn("dht_step_mapping", manual)
        self.assertIn("dht_begin_detection", manual)
        self.assertIn("dht_power_candidate", manual)
        self.assertIn("g_dht_last_valid", manual)
        self.assertIn("g_dht_off_pending", manual)
        self.assertIn("DHT_OFF_TICKS", manual)
        self.assertNotIn("DHT_RETRY_TICKS", manual)
        self.assertNotIn("g_dht_candidate_tries", manual)
        self.assertNotIn("g_dht_try_strong", manual)
        self.assertIn("DHT_DETECTING_STATUS", manual)
        self.assertIn("STR_DHT_DETECTING", manual)
        # v27: automatic DHT11/DHT22 type detection + single menu mode +
        # sensor/pinout graphic backdrop + partial value-only refreshes.
        settings_h = header("settings.h").read_text(encoding="utf-8")
        settings_c = src("settings.c").read_text(encoding="utf-8")
        self.assertIn("MANUAL_MODE_DHT = 4", header("manual.h").read_text(encoding="utf-8"))
        self.assertIn("MANUAL_MODE_ONEWIRE = 5", header("manual.h").read_text(encoding="utf-8"))
        self.assertNotIn("SETTINGS_TEST", settings_h)
        self.assertNotIn("candidate.test_mode == 5U", settings_c)
        self.assertNotIn("STR_TEST_DHT22", menu)
        self.assertIn("dht_screen_update", manual)
        self.assertIn("dht_update_values", manual)
        self.assertIn("g_dht_drawn_hum", manual)
        self.assertIn("ui_text_same", manual)
        self.assertIn("ui_format_u32", manual)
        self.assertIn("ui_text_same", src("ui_text.c").read_text(encoding="utf-8"))
        self.assertIn("ui_draw_dht_background", manual + render)
        self.assertIn("dht_detect_type", manual)
        self.assertIn("dht_humidity_tenths", manual)
        self.assertIn("dht_temperature_tenths", manual)
        self.assertIn("lcr_lcd_fill_rect(64U, 80U, 42U, 12U, MANUAL_BG);", manual)
        self.assertIn("lcr_lcd_fill_rect(64U, 95U, 42U, 12U, MANUAL_BG);", manual)
        self.assertIn('text_at(112U, 80U, "%", MANUAL_DIM);', manual)
        self.assertIn('text_at(112U, 95U, "C", MANUAL_DIM);', manual)
        self.assertIn("LABEL_VALUE_X", manual)
        self.assertIn("text_at(4U, 28U,\n"
                      "                mode_is_ow(g_mode) ? STR_DHT_SERIAL_LABEL\n"
                      "                                   : STR_DHT_TYPE_LABEL,\n"
                      "                MANUAL_FG);", manual)
        self.assertIn("title = onewire_model_name(type);", render)
        self.assertNotIn("STR_DHT_PINOUT", manual + render)
        self.assertIn("kPadX[3]", render)
        self.assertIn("ui_draw_dht_background", render)
        self.assertIn("STR_TEST_DHT11", render)
        self.assertIn("STR_TEST_DHT22", render)
        # v28: realistic DHT housing, white DHT22 / blue DHT11 icon and TEST:
        # Recheck action when no sensor is found. Shared title header is white.
        self.assertIn("body = FG_WHITE;", render)
        self.assertIn("body = PAD_MID_BLUE;", render)
        self.assertIn("ui_draw_header(title);", render)
        self.assertNotIn("title_fg", render)
        self.assertIn("fill_rounded_rect(59U, 20U, 69U, 25U, 2U, BG_BLACK);", render)
        self.assertIn("fill_rounded_rect(61U, 21U, 67U, 24U, 1U, body);", render)
        self.assertIn("fill_rounded_rect(44U, 26U, 84U, 52U, 1U, body);", render)
        self.assertIn("for (uint8_t row = 0U; row < 4U; ++row)", render)
        self.assertIn("lcr_delay_ms(20U);", dht)
        self.assertNotIn("g_bit_widths", dht)
        self.assertNotIn("bool spread", dht)
        self.assertIn("dht_elapsed(t0) > 360UL", dht)
        self.assertIn("bool dht_read(uint8_t out[5], dht_status_t *status)",
                      dht + header("dht.h").read_text(encoding="utf-8"))
        self.assertIn("STR_DHT_RECHECK_HINT", manual)
        self.assertIn("g_dht_status == (uint8_t)DHT_TIMEOUT", manual)
        self.assertIn("g_dht_drawn_recheck", manual)
        self.assertIn("recheck_code", manual)
        dht_dec_h = header("dht_decode.h").read_text(encoding="utf-8")
        dht_dec_c = src("dht_decode.c").read_text(encoding="utf-8")
        self.assertIn("DHT_TYPE_DHT11", dht_dec_h)
        self.assertIn("DHT_TYPE_DHT22", dht_dec_h)
        self.assertIn("dht_detect_type", dht_dec_c)
        self.assertIn("h22 <= 1000U && t22 <= 800U", dht_dec_c)
        self.assertIn("bytes[0] >= 4U && bytes[0] <= 100U", dht_dec_c)
        # v26 power/start-strength and DATA pull-up fixes.
        self.assertIn("probe_drive(kProbeDriveA[g_vdd_role], true);", dht)
        self.assertIn("probe_drive(kProbeDriveB[g_vdd_role], true);", dht)
        self.assertIn("probe_drive(kProbeSense[g_vdd_role], true);", dht)
        self.assertIn("probe_drive(kProbeDriveA[g_gnd_role], false);", dht)
        self.assertIn("probe_drive(kProbeDriveB[g_gnd_role], false);", dht)
        self.assertIn("probe_drive(kProbeSense[g_gnd_role], false);", dht)
        self.assertIn("probe_drive(kProbeDriveA[g_data_role], false);", dht)
        self.assertIn("probe_drive(kProbeDriveB[g_data_role], false);", dht)
        self.assertIn("probe_drive(kProbeSense[g_data_role], false);", dht)
        self.assertIn("probe_configure_input_float(kProbeSense[g_data_role]);", dht)
        self.assertIn("probe_configure_input_pullup(kProbeDriveA[g_data_role]);", dht)
        self.assertIn("probe_configure_input_pullup(kProbeDriveB[g_data_role]);", dht)
        probe_c = src("probe.c").read_text(encoding="utf-8")
        probe_h = header("probe.h").read_text(encoding="utf-8")
        self.assertIn("probe_configure_input_pullup", probe_c + probe_h)
        self.assertIn("probe_configure_input_float", probe_c + probe_h)
        self.assertIn("pin_set_pupd", probe_c)
        self.assertIn("OPENLCR_MANUAL_AVG_CYCLES", manual)
        self.assertNotIn("settings_averaging_factor", manual)
        self.assertIn("settings_continuity_ohms", manual)
        self.assertIn("lcr_buzzer_hold", manual)
        self.assertIn("continuity_code", settings)
        # Manual function hook in main + TEST hold/resume + auto-off reset.
        self.assertIn("manual_service(now)", main)
        self.assertIn("manual_stop();", main)
        self.assertIn("manual_start(menu_open_mode())", main)
        self.assertIn("manual_toggle_hold();", main)
        self.assertIn("} else if (manual_mode_active()) {\n            g_idle_ticks = 0UL;\n            g_auto_expired = 0U;\n            manual_toggle_hold();", main)
        self.assertIn("if (event != 0U) {\n            g_idle_ticks = 0UL;\n            g_auto_expired = 0U;\n        }", main)
        self.assertIn("ui_draw_calibration_status(ok ? STR_CAL_DONE : STR_CAL_FAILED);", main)
        self.assertIn("void ui_draw_calibration_status(const char *text)", render)
        startup_fn = render.split("void ui_draw_startup_screen(void)", 1)[1].split("}", 1)[0]
        self.assertIn("clear_screen_full();", startup_fn)
        self.assertIn("title_centered(78U, OPENLCR_VERSION_STRING);", startup_fn)
        self.assertNotIn("calibration_wait_buttons_release", main)
        self.assertIn("lcr_lcd_fill_rect(0U, 92U, 128U, 36U, BG_BLACK);", render)
        self.assertIn("title_centered(104U, text);", render)
        self.assertIn("g_measure.sample_count = 10U;", manual)
        self.assertIn("ui_center_x_cells(ui_text_cells(s))", render)
        self.assertIn("void ui_draw_header(const char *title)", render)
        self.assertIn("void ui_draw_header(const char *title)",
                      header("measure_extra.h").read_text(encoding="utf-8"))
        self.assertIn("void ui_begin_screen(void)", render)
        self.assertIn("void ui_begin_screen(void)",
                      header("measure_extra.h").read_text(encoding="utf-8"))
        self.assertIn("static bool g_divider_drawn;", render)
        self.assertIn("if (!g_divider_drawn)", render)
        self.assertIn("lcr_lcd_fill_rect(0U, 0U, 128U, 18U, BG_BLACK);", render)
        self.assertIn("lcr_lcd_fill_rect(0U, 19U, 128U, 109U, BG_BLACK);", render)
        self.assertEqual(render.count("clear_screen_full();"), 3)
        self.assertIn("ui_begin_screen();", menu)
        self.assertNotIn("lcr_lcd_clear", menu)
        self.assertIn("void ui_draw_text_centered(uint8_t y, const char *s, uint16_t fg)",
                      render)
        self.assertNotIn("static void text_centered", menu + manual)
        self.assertIn("ui_text_append", manual + render + header("ui_text.h").read_text(encoding="utf-8"))
        self.assertIn("lcr_lcd_fill_rect(22U, 24U, 106U, 18U, BG_BLACK);", render)
        self.assertIn("lcr_lcd_fill_rect(22U, 74U, 106U, 18U, BG_BLACK);", render)
        self.assertNotIn("g_beep_mode", board)
        self.assertNotIn("buzzer_schedule_internal", board)
        # Mapping: ZENER/MODE short/long = next/scroll; TEST short = OK;
        # long TEST is Back up one level; power-off only on top-level screens.
        self.assertIn("if (event == INPUT_EVENT_MODE_SHORT || event == INPUT_EVENT_MODE_LONG) {", menu)
        self.assertIn("g_nav_repeat = (event == INPUT_EVENT_MODE_LONG);", menu)
        self.assertIn("static menu_result_t list_test_short(void)\n{\n    switch (g_selected) {\n    case ITEM_MEASUREMENTS:", menu)
        self.assertNotIn("OK = recalibrate", menu)
        self.assertNotIn("SCREEN_CALIBRATION", menu + menu_h)
        self.assertIn("if (event == INPUT_EVENT_TEST_SHORT) { /* OK = yes, wipe user data */", menu)
        self.assertIn("storage_erase_page();", menu)
        self.assertIn("return MENU_RESULT_RECALIBRATE;", menu)
        self.assertIn("if (result == MENU_RESULT_RECALIBRATE) {", main)
        self.assertIn("ui_draw_startup_screen();", main)
        self.assertIn("ui_draw_calibration_status(STR_KEEP_OPEN);", main)
        self.assertIn("menu_tick_5ms();", main)
        self.assertNotIn("handle_ir_calibration", main)
        self.assertNotIn("cal_request", main)
        self.assertNotIn("GPIOB_BSRR", measure)
        self.assertIn("if (event == INPUT_EVENT_TEST_LONG && g_menu_active == 0U) {\n            long_test_back();\n            continue;\n        }", main)
        self.assertIn("static void long_test_back(void)", main)
        self.assertIn("if (manual_mode_active()) {\n        uint8_t mode = manual_active_mode();\n        enter_menu_measurement(mode);\n        return;\n    }", main)
        self.assertIn("if (!zener_enabled() && input_ir_switch_high()\n        && g_ir_screen != IR_SCREEN_WAVE) {", main)
        self.assertIn("g_ir_screen = IR_SCREEN_WAVE;\n        draw_ir_current_page(true);", main)
        self.assertIn("menu_flush_settings();\n    power_off_long_press();", main)
        self.assertIn("menu_reopen_pc();", main + menu + menu_h)
        self.assertIn("g_menu_active = 1U;\n    menu_reopen_pc();", main)
        self.assertIn("menu_reopen_measurement(mode);", main + menu + menu_h)
        self.assertIn("void menu_reopen_pc(void)", menu)
        self.assertIn("void menu_reopen_measurement(uint8_t manual_mode)", menu)
        self.assertIn("uint8_t manual_active_mode(void)", manual + header("manual.h").read_text(encoding="utf-8"))
        self.assertNotIn("OPENLCR_FEATURE_MENU", main)
        self.assertNotIn("OPENLCR_FEATURE_TEST_BEEP", header("config.h").read_text(encoding="utf-8") + board)
        self.assertIn("if (event == INPUT_EVENT_TEST_LONG) {\n        if (g_screen == SCREEN_LIST) {\n            return MENU_RESULT_EXIT;", menu)
        self.assertIn("if (g_screen == SCREEN_CONFIRM_RESET) {\n            return back_to_settings();\n        }", menu)
        self.assertIn("return (event == INPUT_EVENT_TEST_SHORT) ? list_test_short()", menu)
        self.assertIn("lcr_lcd_fill_rect(0U, 21U, 128U, 90U, MENU_BG);", menu)
        self.assertIn("draw_row(old_item, false, false);\n    draw_row(g_selected, true, false);", menu)
        self.assertNotIn("g_page", menu)
        self.assertNotIn("MENU_PAGES", menu)
        self.assertNotIn("draw_page_badge", menu)
        self.assertNotIn("MENU_VISIBLE_ROWS", menu)
        self.assertNotIn("draw_page_rows", menu)
        # Buzzer: PB8 AF5 via GPIOB_AFRH + TIM8 MOE/BDTR bit15.
        self.assertIn("GPIOB_AFRH", regs)
        self.assertIn("TIM8_BDTR", regs)
        self.assertIn("GPIOB_AFRH = (GPIOB_AFRH & ~0x0000000fUL) | 0x00000005UL;", board)
        self.assertIn("TIM8_BDTR |= 0x8000UL;", board)
        self.assertNotIn("GPIOB_AFRL", board)
        init_part = board.split("void lcr_init(void)", 1)[1]
        self.assertLess(init_part.index("GPIOB_BRR = (1UL << 3);"),
                        init_part.index("board_timers_init();"))
        # IR mode: Zener suppressed, MODE cycles waveform/info/history, no calibration shortcut.
        self.assertIn("ir_advance_screen", main)
        self.assertIn("g_ir_screen", main)
        self.assertIn("ui_draw_ir_info", main + render)
        self.assertIn("ui_draw_ir_history", main + render)
        self.assertIn("ir_reset_info", main)
        self.assertIn("if (ir_switch && zener_enabled())", main)
        self.assertIn("if (input_ir_switch_high()) {", main)
        flow = main.split("static void run_calibration_flow", 1)[1].split("static void set_pf6", 1)[0]
        self.assertIn("GPIOB_BSRR = (1UL << 3)", flow)
        self.assertLess(flow.index("GPIOB_BSRR = (1UL << 3)"), flow.index("calibration_short_state"))
        self.assertIn("GPIOB_BRR = (1UL << 3)", flow)
        self.assertNotIn("input_mode_pressed", flow)
        self.assertNotIn("wait_buttons_release", flow)
        self.assertNotIn("measure_cancel", measure + main + extra + render
                         + header("measure.h").read_text(encoding="utf-8"))
        self.assertNotIn("abort_measurement_cleanup", main)
        self.assertNotIn("cancel_beep", main)
        self.assertNotIn("cancel_measurement_if_requested", main)
        self.assertIn("settings_validate", settings)
        self.assertIn("settings_serialize", settings)
        self.assertIn("settings_deserialize", settings)
        self.assertIn("STORAGE_RECORD_MAGIC", storage)
        self.assertIn("crc8_bytes", storage)
        self.assertIn("STORAGE_PAGE_ADDR", storage)
        self.assertIn("STORAGE_PAGE_ADDR   0x0800FE00UL", header("storage.h").read_text(encoding="utf-8"))
        self.assertIn("_Static_assert", storage)
        self.assertNotIn("CAL_RECORD_ADDR", storage)
        self.assertIn("ui_begin_screen", render)
        self.assertIn("g_id_cache_valid", render)
        self.assertNotIn("title_centered_at", render)
        self.assertIn("result_begin", render)
        self.assertIn("result_begin_clear", render)
        self.assertIn("g_result_key_valid", render)
        self.assertIn("roles_key", render)
        self.assertIn("g_ir_result_data", render)
        self.assertIn("g_ir_info_lines", render)
        self.assertIn("g_ir_history_lines", render)
        self.assertIn("patch_ir_line", render)
        self.assertIn("g_info_lines", manual)
        self.assertIn("g_info_pot_mapped", manual)
        self.assertIn("patch_field_fg", manual)
        self.assertNotIn("lcr_lcd_fill_rect(0U, 22U, 128U, 90U, MANUAL_BG);", manual)
        self.assertIn("glyphs[21]", lcd)
        self.assertIn("measure_scan_pass", measure)
        self.assertIn("measure_state_t first = g_measure", measure)
        self.assertIn("residual", measure.lower())
        self.assertIn("product > 0xffffUL", extra)
        # current build: fast per-pair manual measurement eliminates full-scan hangs;
        # stock-style backdrops/partial values; Pot/DHT info pages; -Oz
        # selective build; terminology titles.
        self.assertIn("measure_manual_resistance", measure)
        self.assertIn("MANUAL_SCAN_PERIOD_TICKS 2U", manual)
        self.assertIn("LIVE_RESCAN_TICKS 400U", manual)
        self.assertIn("g_live_pair", manual)
        self.assertIn("if (q < 169U)", measure)
        self.assertNotIn("measure_component_scan();", manual)
        probe_c = src("probe.c").read_text(encoding="utf-8")
        self.assertIn("sample_probe_adc", probe_c)
        self.assertIn("sample_delay", probe_c)
        self.assertIn("inputs_tick_5ms", probe_c)
        self.assertNotIn("probe_sample_adc_fast", probe_c)
        self.assertIn("sample_probe_adc(PROBE_PIN(16), 25U)", measure)
        self.assertIn("resistance_from_samples", measure)
        self.assertIn("*value = (q1 + q2) >> 1;", measure)
        self.assertNotIn("uint16_t q1 = (x != 0U)", measure)
        self.assertIn("ui_draw_resistance_backdrop", render + manual)
        self.assertIn("ui_draw_pot_backdrop", render + manual)
        self.assertIn("ui_draw_manual_info_backdrop", render + manual)
        self.assertIn("STR_ZENER_BACK_HINT", manual)
        self.assertIn("STR_POT_INFO", manual)
        self.assertIn("STR_DHT_INFO_TITLE", manual)
        self.assertIn("g_pot_faults", manual)
        self.assertIn("g_pot_track_status", manual)
        self.assertIn("g_pot_min_pos", manual)
        self.assertIn("STR_POT_WEAR", manual)
        for fn in ("pot_reset_state", "pot_lock_mapping", "pot_process_cycle",
                   "pot_info_screen_update", "pot_percent"):
            self.assertIn(fn, manual)
        self.assertIn("POT_MISS_LIMIT", manual)
        self.assertIn("POT_LOCK_CYCLES", manual)
        self.assertIn("POT_STABLE_CYCLES", manual)
        self.assertIn("POT_BAR_X", manual)
        self.assertIn("STR_POT_WIPER", manual)
        self.assertIn("STR_POT_TURN", manual)
        self.assertIn("STR_POT_MIS", manual)
        self.assertIn("g_pot_bar_width", manual)
        self.assertIn("g_pot_stable", manual)
        self.assertIn("lcr_lcd_draw_char12((uint8_t)(x + i * 6U), y, value[i], fg, MANUAL_BG);", manual)
        self.assertIn("text_at(76U, 98U, STR_POT_MIS, MANUAL_FG);", manual)
        self.assertIn("patch_field_fg(g_info_lines[6], sizeof(g_info_lines[6]), val,\n                   106U, 98U, MANUAL_FG);", manual)
        self.assertIn("text_at(76U, 98U, STR_POT_ERR, MANUAL_FG);", manual)
        self.assertNotIn("wiper_drop", manual)
        self.assertNotIn("g_dht_try_strong", manual)
        self.assertNotIn("g_dht_lock_strong", manual)
        self.assertIn("g_dht_raw[9]", manual)
        self.assertIn("g_dht_checksum_ok", manual)
        self.assertNotIn("strong_pullup", dht)
        self.assertIn("dht_record_result", manual)
        onewire_c = src("onewire.c").read_text(encoding="utf-8")
        onewire_h = header("onewire.h").read_text(encoding="utf-8")
        self.assertIn("onewire_probe", dht + onewire_h)
        self.assertIn("onewire_start_convert", dht)
        self.assertIn("onewire_read_scratchpad", dht)
        self.assertIn("onewire_crc8", onewire_c)
        self.assertIn("OW_FAMILY_DS18B20", onewire_c)
        self.assertIn("onewire_validate_rom(rom)", dht)
        self.assertIn("g_ow_rom[OW_ROM_SIZE]", manual)
        self.assertIn("onewire_format_serial(g_ow_rom, val)", manual)
        self.assertIn("STR_DHT_SERIAL_LABEL", manual)
        self.assertIn("onewire_model_name", manual + render)
        self.assertIn("kOwModels", onewire_c)
        self.assertIn("DS18B20", onewire_c)
        self.assertIn("if (changed) {", manual)
        self.assertIn("for (uint8_t i = 0U; i < OW_ROM_SIZE; ++i) {\n                *p++ = g_ow_rom[i];", manual)
        self.assertIn("ow_delay_us(2U);\n    ow_line_release();\n    ow_delay_us(8U);\n    bool bit = data_high();", dht)
        self.assertIn("} else {\n        ow_delay_us(60U);\n        ow_line_release();\n        ow_delay_us(10U);", dht)
        self.assertIn("SYSTICK_CTRL = 5;", dht)
        self.assertIn("uint32_t limit = us * 48UL;", dht)
        self.assertIn("ow_line_low();", dht)
        self.assertIn("ow_line_release();", dht)
        self.assertIn("ow_setup_pins();", dht)
        self.assertIn("onewire_crc8(rom, 7U) == rom[7]", onewire_c)
        self.assertNotIn("onewire_crc8(rom, 8U)", dht)
        self.assertNotIn("return present && data_high();", dht)
        self.assertIn("ow_delay_us(480U);\n    return data_high();", dht)
        self.assertIn("PC_FUNCTION_ONEWIRE", src("pc_link.c").read_text(encoding="utf-8") + header("pc_link.h").read_text(encoding="utf-8") + main)
        self.assertIn("0x000087FFU", src("pc_link.c").read_text(encoding="utf-8"))
        self.assertIn("STR_POT_TITLE", render)
        self.assertIn("ui_draw_header", render)
        self.assertNotIn("screen_header", render)
        self.assertIn("ui_draw_header(pnp ? STR_P_JFET : STR_N_JFET);", render)
        self.assertIn("ui_draw_header(STR_ZENER_DIODE);", render)
        self.assertIn("STR_VZ", render)
        self.assertIn("STR_TEST_MEASURE", render)
        self.assertIn("draw_stock_backdrop", render)
        self.assertIn("discharge_probes()", extra + measure)
        self.assertNotIn("discharge_probes(true)", extra + measure + render)
        self.assertNotIn("discharge_and_check_probes(false)", main + calibration)
        self.assertNotIn("measure_external_battery", main + probe_c + header("probe.h").read_text(encoding="utf-8"))
        self.assertIn("discharge_core(false)", probe_c)
        self.assertIn("discharge_core(true)", probe_c)
        self.assertIn("configure_input_pull", probe_c)
        self.assertIn("void discharge_probes(void)", probe_c + header("probe.h").read_text(encoding="utf-8"))
        self.assertIn("bool discharge_and_check_probes(void)", probe_c + header("probe.h").read_text(encoding="utf-8"))
        self.assertIn("identification_title", render)
        self.assertIn("bool stock_screen = g_id_cache_valid && (g_id_cache & 0x80U) == 0U;", render)
        self.assertIn("lcr_lcd_fill_rect(0U, 2U, 128U, 16U, BG_BLACK);", render)
        self.assertNotIn("lcr_lcd_fill_rect(0U, 26U, 128U, 18U, BG_BLACK);", render)
        self.assertIn("pot_prompt()", manual)
        self.assertIn("patch_centered_row(g_info_lines[0], sizeof(g_info_lines[0]),\n                           pot_prompt(), 84U, MANUAL_DIM);", manual)
        self.assertNotIn("STR_OR_DAMAGED", render + header("ui_strings.h").read_text(encoding="utf-8"))
        self.assertIn("static const uint8_t box_x[7] = {19U, 32U, 44U, 62U, 74U, 87U, 99U};", render)
        self.assertNotIn("run_battery_measurement", main)
        self.assertNotIn("enter_battery_mode", main)
        self.assertNotIn("ui_draw_battery_ready", main + render)
        self.assertNotIn("render_battery_result", main + render)
        self.assertNotIn("g_battery_active", main)
        self.assertNotIn("MENU_RESULT_BATTERY", menu + menu_h)
        self.assertNotIn("STR_BATTERY", menu + header("ui_strings.h").read_text(encoding="utf-8"))
        self.assertNotIn("STR_CONNECT_BATTERY", header("ui_strings.h").read_text(encoding="utf-8"))
        self.assertNotIn("STR_OPEN_HINT", menu + header("ui_strings.h").read_text(encoding="utf-8"))
        self.assertNotIn("CLS_BATTERY", measure + render + header("measure.h").read_text(encoding="utf-8"))
        self.assertIn("UI_FONT_GLYPHS 76U", header("ui_assets.h").read_text(encoding="utf-8"))
        self.assertIn("g_ui_font_index", src("ui_assets.c").read_text(encoding="utf-8"))
        self.assertNotIn("resistance_info_screen_update", manual)
        self.assertIn("if (!(mode_is_sensor(g_mode) || g_mode == (uint8_t)MANUAL_MODE_POT))", manual)
        self.assertIn("probe_pin_sample(", measure)
        self.assertNotIn("pin_check_sample", extra)
        adc_src = src("adc.c").read_text(encoding="utf-8")
        self.assertIn("adc_wait_endc_clear_internal", adc_src)
        self.assertIn("adc_start_conversion();\n    if (!adc_wait_endc_clear_internal())", adc_src)
        self.assertNotIn("adc_start_wait_clear_internal", adc_src)
        self.assertNotIn("__aeabi_memclr", src("runtime.c").read_text(encoding="utf-8"))
        self.assertIn("kAllProbes", probe_c)
        self.assertIn("kDriveProbes", probe_c)
        self.assertIn("ir_reset_info();\n                g_ir_has_last = 0U;", main)
        self.assertIn("if (input_mode_pressed() || input_test_pressed())", main)
        self.assertIn("if (g_ir_screen == IR_SCREEN_HISTORY)", main)
        self.assertIn("if (++g_bat_low_count >= 2U)", main)
        self.assertIn("g_bat_low_count = 0U;", main)
        self.assertIn("static void run_calibration_flow(void)\n{\n    ui_draw_calibration_status(STR_KEEP_OPEN);", main)
        self.assertNotIn("prev_payload", main)
        self.assertNotIn("calibration_restore_payload", main)
        self.assertNotIn("had_valid_record", main)
        self.assertIn("discharge_and_check_probes()", calibration)
        self.assertNotIn("CLS_BATTERY", measure)
        self.assertIn("resistance_status", manual)
        self.assertIn("ui_begin_screen();\n    ui_draw_header(STR_ZENER_DIODE);", render)
        self.assertIn("title_centered(100U, STR_MEASURING);", render)
        self.assertIn("text(37U, 87U, \"--\");", render)
        self.assertIn("title_centered(112U, STR_TEST_MEASURE);", render)
        self.assertIn('#define STR_ZENER_DIODE "Zener Diode"', header("ui_strings.h").read_text(encoding="utf-8"))
        self.assertIn('#define STR_VZ "Vz:"', header("ui_strings.h").read_text(encoding="utf-8"))
        self.assertNotIn("STR_VOLTAGE_REGULATOR", header("ui_strings.h").read_text(encoding="utf-8"))
        self.assertNotIn("STR_VEXT", header("ui_strings.h").read_text(encoding="utf-8"))
        self.assertNotIn("STR_MANUAL_CONT_OK", header("ui_strings.h").read_text(encoding="utf-8"))
        self.assertIn("timing_ok", calibration)
        builder_src = (ROOT / "tools" / "builder.py").read_text(encoding="utf-8")
        self.assertIn("oz_files", builder_src)
        oz_section = builder_src.split("oz_files", 1)[1]
        self.assertIn('"probe.c"', oz_section)
        self.assertIn('"calibration.c"', oz_section)
        self.assertIn('"adc.c"', oz_section)
        self.assertIn('"board.c"', oz_section)


    def test_ui_font_subset_covers_used_characters(self):
        assets = src("ui_assets.c").read_text(encoding="utf-8")
        match = re.search(
            r"static const uint8_t g_ui_font_index\[[^\]]+\]\s*=\s*\{(.*?)\};",
            assets,
            re.S,
        )
        self.assertIsNotNone(match)
        mapping = [int(x) for x in re.findall(r"(\d+)U", match.group(1))]
        self.assertEqual(len(mapping), 95)
        self.assertEqual(sum(1 for v in mapping if v != 0), 75)
        self.assertEqual(sorted(v for v in mapping if v != 0), list(range(1, 76)))
        used = set("0123456789")
        scan_paths = sorted(SRC_DIR.rglob("*.c")) + [header("ui_strings.h")]
        for path in scan_paths:
            text = path.read_text(encoding="utf-8")
            text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
            text = re.sub(r"//[^\n]*", "", text)
            for literal in re.finditer(r'"((?:\\.|[^"\\])*)"', text):
                try:
                    value = bytes(literal.group(1), "utf8").decode("unicode_escape")
                except UnicodeDecodeError:
                    value = literal.group(1)
                used.update(value)
            for literal in re.finditer(r"'((?:\\.|[^'\\])+)'", text):
                if len(literal.group(1)) == 1 and not literal.group(1).startswith("\\"):
                    used.add(literal.group(1))
        for ch in sorted(c for c in used if 32 <= ord(c) <= 126):
            idx = ord(ch) - 32
            self.assertNotEqual(
                mapping[idx], 0,
                f"missing glyph for U+{ord(ch):04X} {ch!r}",
            )

    def test_packaging_erases_final_persistence_page(self):
        stock = ROOT / "APP_LCR-P1-EN_V1.2.0_261111.bin"
        if not stock.is_file():
            self.skipTest("stock firmware sample required")
        with tempfile.TemporaryDirectory() as tmp:
            tmpdir = Path(tmp)
            out_dir = tmpdir / "build"
            raw, _ = build.build(out_dir, build_date="Dec 21 2026")
            usb = tmpdir / "usb.bin"
            result = subprocess.run([
                sys.executable, str(ROOT / "tools" / "openlcr.py"), "package",
                str(out_dir / "openlcr.bin"), "--stock", str(stock),
                "--output", str(usb),
            ], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn(sha256(raw), result.stdout)
            self.assertIn("Final persistence page erased (0xFF)", result.stdout)
            packaged = usb.read_bytes()
            self.assertEqual(len(packaged), 59324)
            blocks = flasher.wire_plan(packaged)
            stock_blocks = flasher.wire_plan(stock.read_bytes())
            erased_final = b"\xff" * (flasher.BLOCK_SIZE - len(flasher.END)) + flasher.END
            self.assertEqual(len(blocks), len(stock_blocks))
            self.assertEqual(blocks[-1], erased_final)
            self.assertEqual(packaged[58880:], b"\xff" * (len(packaged) - 58880))

            # Any structurally valid image is accepted; there is no hash allowlist.
            modified = bytearray(raw)
            modified[1024] ^= 0x01
            modified_path = tmpdir / "modified.bin"
            modified_path.write_bytes(modified)
            usb_modified = tmpdir / "modified-usb.bin"
            accepted = subprocess.run([
                sys.executable, str(ROOT / "tools" / "openlcr.py"), "package",
                str(modified_path), "--stock", str(stock),
                "--output", str(usb_modified),
            ], capture_output=True, text=True)
            self.assertEqual(accepted.returncode, 0, accepted.stderr)
            self.assertIn(sha256(modified), accepted.stdout)
            modified_packaged = usb_modified.read_bytes()
            self.assertEqual(modified_packaged[:len(modified)], bytes(modified))
            self.assertEqual(modified_packaged[len(modified):],
                             b"\xff" * (len(modified_packaged) - len(modified)))
            self.assertEqual(flasher.wire_plan(modified_packaged)[-1], erased_final)

            # Layout safety rejects an image overlapping the persistence page.
            oversized = tmpdir / "oversized.bin"
            oversized.write_bytes(bytes(raw) + b"\x00" * (CALIBRATION_PAGE_START - build.BASE - len(raw) + 1))
            rejected = subprocess.run([
                sys.executable, str(ROOT / "tools" / "openlcr.py"),
                "inspect", str(oversized),
            ], capture_output=True, text=True)
            self.assertNotEqual(rejected.returncode, 0)
            self.assertIn("application window", rejected.stderr)

    def test_dispatch_separates_acquisition_from_rendering(self):
        main = src("main.c").read_text(encoding="utf-8")
        render = src("render.c").read_text(encoding="utf-8")
        acquire = src("measure_extra.c").read_text(encoding="utf-8")
        self.assertIn("measure_dispatch_acquire();\n    measure_dispatch_render();", main)
        self.assertIn("switch ((dispatch_kind_t)g_measure.dispatch_kind)", render)
        self.assertIn("void measure_dispatch_acquire(void)", acquire)
        self.assertIn("g_measure.dispatch_kind = kind;", acquire)
        for helper in ("timed_inductance_candidate", "class3_ir_value_helper",
                       "class3_cap_value_helper", "acquire_esr",
                       "acquire_voltage_loss", "measurement_pair_timing"):
            self.assertIn(helper, acquire)
            self.assertNotIn(helper, render)

    def test_resistance_units_use_omega_glyph(self):
        render = src("render.c").read_text(encoding="utf-8")
        manual = src("manual.c").read_text(encoding="utf-8")
        strings = header("ui_strings.h").read_text(encoding="utf-8")
        assets = src("ui_assets.c").read_text(encoding="utf-8")
        assets_h = header("ui_assets.h").read_text(encoding="utf-8")
        self.assertIn("UI_FONT_OMEGA  0x7FU", assets_h)
        self.assertIn("if (codepoint == UI_FONT_OMEGA)", assets)
        self.assertIn('#define STR_UNIT_OHM "\\177"', strings)
        self.assertIn("STR_UNIT_KOHM", strings)
        self.assertIn("STR_UNIT_MOHM", strings)
        self.assertIn("STR_UNIT_SP_OHM", strings)
        self.assertIn("STR_UNIT_SP_KOHM", strings)
        self.assertIn("STR_UNIT_SP_MOHM", strings)
        self.assertNotIn('"OHM"', render)
        self.assertNotIn('"KOHM"', render)
        self.assertNotIn('"MOHM"', render)
        self.assertNotIn('"OHM"', manual)
        self.assertIn("STR_UNIT_OHM", render)
        self.assertIn("STR_UNIT_KOHM", render)
        self.assertIn("STR_UNIT_MOHM", render)
        self.assertNotIn("STR_UNIT_SP_OHM", render)
        self.assertIn("STR_UNIT_SP_OHM", manual)

    def test_persistence_record_uses_final_flash_page(self):
        cal = src("calibration.c").read_text(encoding="utf-8")
        storage = src("storage.c").read_text(encoding="utf-8")
        main = src("main.c").read_text(encoding="utf-8")
        storage_h = header("storage.h").read_text(encoding="utf-8")
        self.assertNotIn("calibration_save_safe_record", cal + header("calibration.h").read_text(encoding="utf-8"))
        self.assertIn("storage_save_all", main)
        self.assertIn("storage_read_calibration", cal)
        storage_c = src("storage.c").read_text(encoding="utf-8")
        self.assertIn("bool storage_erase_page(void)", storage_c)
        self.assertIn("flash_erase_persist_page()", storage_c)
        self.assertIn("calibration_run_open_calibration", cal)
        self.assertIn("CAL_SCALE_MIN", cal)
        self.assertIn("STORAGE_PAGE_ADDR   0x0800FE00UL", storage_h)
        self.assertIn("STORAGE_RECORD_MAGIC", storage_h)
        self.assertIn("STORAGE_PAGE_ADDR", storage)
        self.assertIn("RECORD_SIZE 48UL", storage)
        self.assertIn("_Static_assert", storage)
        self.assertNotIn("CAL_RECORD_ADDR", storage)
        self.assertNotIn("CAL_SAFE", storage)

    def test_stock_ui_and_timer_features_present(self):
        render = src("render.c").read_text(encoding="utf-8")
        main = src("main.c").read_text(encoding="utf-8")
        board = src("board.c").read_text(encoding="utf-8")
        menu = src("menu.c").read_text(encoding="utf-8")
        startup = src("startup.c").read_text(encoding="utf-8")
        self.assertIn("symbol_mosfet", render)
        self.assertIn("symbol_bjt", render)
        self.assertIn("symbol_jfet", render)
        self.assertIn("symbol_igbt", render)
        self.assertIn("symbol_scr", render)
        self.assertIn("symbol_triac", render)
        self.assertIn("diagram_dual_resistor", render)
        self.assertIn("diagram_dual_diode", render)
        self.assertIn("draw_dual_resistance_row", render)
        self.assertIn("render_dual_diode_dispatch", render)
        self.assertIn("stock_dec2", render)
        self.assertIn("STR_POWER_OFF_IN", render)
        self.assertIn("acquire_esr", src("measure_extra.c").read_text(encoding="utf-8"))
        self.assertIn("acquire_voltage_loss", src("measure_extra.c").read_text(encoding="utf-8"))
        self.assertIn("zener_sample_and_scale", src("measure_extra.c").read_text(encoding="utf-8"))
        self.assertIn("adc_read_data_word", src("adc.c").read_text(encoding="utf-8"))
        self.assertIn("inputs_tick_5ms", src("inputs.c").read_text(encoding="utf-8"))
        self.assertIn("run_calibration_flow", main)
        self.assertIn("irq20_tim6_handler", board)
        self.assertIn("TIM6_ARR = 4999", board)
        self.assertIn("TIM8_ARR = 369", board)
        self.assertIn("irq20_tim6_handler", startup)
        self.assertIn("lcr_beep_schedule(50U)", menu)
        self.assertIn("lcr_beep_schedule(100U)", main)
        self.assertNotIn("lcr_beep_schedule(50U)", main)
        self.assertIn("lcr_beep_schedule(20U)", src("inputs.c").read_text(encoding="utf-8"))
        self.assertIn("lcr_beep_schedule(15U)", menu)
        self.assertIn("if (manual_mode_active()) {\n            (void)manual_handle_mode_short();", main)
        self.assertIn("} else {\n            toggle_zener_mode();\n        }", main)
        self.assertIn("ui_draw_low_power_screen", main)
