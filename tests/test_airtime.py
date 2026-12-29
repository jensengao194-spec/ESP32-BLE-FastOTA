import unittest

from bench.airtime import cycles


class AirtimeTests(unittest.TestCase):
    def test_single_and_split_writes(self):
        with self.assertRaises(ValueError):
            cycles(0)
        self.assertEqual(cycles(1), (1, 424))
        self.assertEqual(cycles(243), (1, 1392))
        self.assertEqual(cycles(244), (2, 1392 + 392))
        self.assertEqual(cycles(494), (2, 2784))
        self.assertEqual(cycles(495), (3, 2784 + 424))

    def test_fixed_full_image(self):
        self.assertEqual(divmod(1550184, 494), (3138, 12))
        self.assertEqual(cycles(1550184), (6277, 8736660))
