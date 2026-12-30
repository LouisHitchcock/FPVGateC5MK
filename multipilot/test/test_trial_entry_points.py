"""Guard trial confirmation entry points, including passive USB dashboard traffic."""
import pathlib
import unittest

SRC = pathlib.Path(__file__).resolve().parents[1] / "src"


class TrialEntryPoints(unittest.TestCase):
    def test_usb_dashboard_and_revision_probe_cannot_validate(self):
        node = (SRC / "node.cpp").read_text()
        for source in SRC.glob("*.cpp"):
            if source.name != "node.cpp":
                self.assertNotIn("confirmImage(", source.read_text(), source.name)
        usb_handler = node.split("bool usbByte(", 1)[1].split("void rhSample(", 1)[0]
        self.assertNotIn("confirmImage(", usb_handler)

    def test_confirmation_requires_heartbeat_or_explicit_override(self):
        node = (SRC / "node.cpp").read_text()
        self.assertEqual(node.count("confirmImage();"), 2)
        self.assertRegex(
            node,
            r"if \(core->statusQueries != queriesBefore\)\s*\{[^{}]*\bconfirmImage\(\);[^{}]*\}",
        )
        self.assertRegex(node, r'!strcmp\(sub, "confirm-standalone"\)\)\s*\{\s*confirmImage\(\);')
        self.assertRegex(node, r'if \(esp_ota_mark_app_valid_cancel_rollback\(\) == ESP_OK\) onTrial = false;')


if __name__ == "__main__":
    unittest.main()
