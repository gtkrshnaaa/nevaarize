#!/usr/bin/env python3
"""Enforce English-only repository prose and punctuation hygiene."""

from __future__ import annotations

import argparse
import re
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SELF_PATH = Path(__file__).resolve()

# Distinctive Indonesian function words and prose terms that are not valid
# English and do not collide with common code identifiers or example data.
NON_ENGLISH_TERMS = (
    "yang", "untuk", "dengan", "tidak", "dari", "mereka", "adalah", "sudah",
    "belum", "harus", "bisa", "karena", "sebagai", "secara", "lewat",
    "sekarang", "nanti", "kalau", "jika", "tapi", "lebih", "paling", "hanya",
    "juga", "supaya", "agar", "oleh", "tanpa", "seperti", "kepada", "tentang",
    "setelah", "sebelum", "selama", "sampai", "hingga", "sehingga", "tetapi",
    "namun", "ialah", "merupakan", "menjadi", "membuat", "menggunakan",
    "dijalankan", "ditulis", "dibaca", "disimpan", "diambil", "dikembalikan",
    "berfungsi", "variabel", "komentar", "contoh", "masukan", "keluaran",
    "jalankan", "kembali", "mengembalikan", "menghitung", "menampilkan",
    "memeriksa", "membaca", "menulis", "menyimpan", "mengambil", "memiliki",
    "mengandung", "berisi", "terdapat", "terletak", "terjadi", "dilakukan",
    "ditambahkan", "dihapus", "diubah", "diperbarui", "ditangani", "dilewati",
    "kegagalan", "kesalahan", "berhasil", "gagal", "sederhana", "kompleks",
    "panjang", "pendek", "kosong", "penuh", "pertama", "terakhir",
    "sebelumnya", "berikutnya", "kemarin", "minggu", "bulan", "tahun", "jam",
    "menit", "detik", "kali", "waktu", "tempat", "ukuran", "jumlah", "nomor",
    "urutan", "daftar", "tabel", "baris", "kolom", "karakter", "kata",
    "kalimat", "teks", "angka", "bilangan", "objek", "kelas", "metode",
    "properti", "argumen", "pengguna", "pengembang", "aplikasi", "kode",
    "berkas", "direktori", "jalur", "jaringan", "klien", "basisdata", "memori",
    "penyimpanan", "utas", "kunci", "semafor", "kanal", "antrean", "tugas",
    "pekerjaan", "pekerja", "perintah", "pilihan", "pengaturan", "konfigurasi",
    "lisensi", "izin", "akses", "keamanan", "enkripsi", "dekripsi", "tanda",
    "tangan", "rahasia", "publik", "privat", "acak", "benih", "alamat",
    "protokol", "permintaan", "tanggapan", "balasan", "sesi", "klaim",
    "kedaluwarsa", "tanggal", "zona", "validasi", "galat", "pengecualian",
    "lempar", "tangkap", "blok", "percabangan", "kondisi", "pernyataan",
    "ekspresi", "tipe", "jenis", "konstanta", "dokumentasi", "panduan", "uji",
    "tes", "pengujian", "verifikasi", "kinerja", "performa", "kecepatan",
    "optimasi", "peringatan", "saran", "petunjuk", "bantuan", "informasi",
    "pesan", "standar", "pustaka", "modul", "paket", "impor", "ekspor",
    "deklarasi", "definisi", "panggilan", "kembalian", "lingkup", "ruang",
    "prosedur", "struktur", "antarmuka", "implementasi", "warisan",
    "polimorfisme", "enkapsulasi", "abstraksi", "generik", "templat",
    "kontainer", "vektor", "peta", "himpunan", "tumpukan", "pohon", "graf",
    "matriks", "algoritma", "pecahan", "logika", "bita", "penunjuk",
    "referensi", "saluran", "sistem", "operasi", "sinkronisasi", "asinkron",
    "paralel", "konkuren", "lapisan", "koneksi", "soket", "aliran", "penyangga",
    "perangkat", "sertifikat", "sidik", "simulasi", "pelatihan", "bobot",
    "aktivasi", "gradien", "iterasi", "langkah", "tingkat", "pembelajaran",
    "penggunaan", "prosesor", "instruksi", "masuk", "keluar", "tutup",
    "tunggu", "tidur", "bangun", "hentikan", "mulai", "selesai", "aktif",
    "nonaktif", "halo", "selamat", "terima", "kasih", "maaf", "tolong",
    "silakan", "mohon", "maafkan", "jumpa", "salam", "kenal", "semoga",
    "sukses", "kiri", "kanan",
)

TERM_PATTERN = re.compile(
    r"(?<![A-Za-z0-9_])("
    + "|".join(sorted(NON_ENGLISH_TERMS, key=len, reverse=True))
    + r")(?![A-Za-z0-9_])",
    re.IGNORECASE,
)

IGNORED_DIRS = {
    ".git",
    ".agyasbrainengine_context_archive",
    ".agyasbrainengine_context_window",
    ".aicodeeditor_context_archive",
    ".aicodeeditor_context_window",
    "__pycache__",
    "bin",
    "build",
    "dist",
    "z_listing",
}


def is_ignored(relative: Path) -> bool:
    parts = relative.parts
    if any(part in IGNORED_DIRS for part in parts):
        return True
    return (
        len(parts) >= 3
        and parts[0] == "tests"
        and parts[1] == "fuzz"
        and parts[2].startswith("corpus_")
    )


def scan_text(text: str) -> tuple[list[tuple[int, str, str]], list[tuple[int, str, str]]]:
    language: list[tuple[int, str, str]] = []
    punctuation: list[tuple[int, str, str]] = []
    for line_number, line in enumerate(text.splitlines(), 1):
        matches = sorted({match.group(1).lower() for match in TERM_PATTERN.finditer(line)})
        snippet = line.strip()[:160]
        if matches:
            language.append((line_number, ", ".join(matches), snippet))
        if "\u2014" in line:
            punctuation.append((line_number, "em dash", snippet))
        if any(ord(character) >= 0x1F000 for character in line):
            punctuation.append((line_number, "emoji-like code point", snippet))
    return language, punctuation


def scan_root(root: Path) -> tuple[list[tuple[str, int, str, str]], list[tuple[str, int, str, str]]]:
    language: list[tuple[str, int, str, str]] = []
    punctuation: list[tuple[str, int, str, str]] = []
    for path in sorted(root.rglob("*")):
        if not path.is_file():
            continue
        if path.resolve() == SELF_PATH:
            continue
        relative = path.relative_to(root)
        if is_ignored(relative):
            continue
        try:
            data = path.read_bytes()
        except OSError:
            continue
        if b"\x00" in data:
            continue
        try:
            text = data.decode("utf-8")
        except UnicodeDecodeError:
            continue
        language_hits, punctuation_hits = scan_text(text)
        for line_number, terms, snippet in language_hits:
            language.append((relative.as_posix(), line_number, terms, snippet))
        for line_number, detail, snippet in punctuation_hits:
            punctuation.append((relative.as_posix(), line_number, detail, snippet))
    return language, punctuation


def self_test() -> bool:
    with tempfile.TemporaryDirectory(prefix="nevaarize-hygiene-") as temp_dir:
        root = Path(temp_dir)
        (root / "bad.cpp").write_text("// Helper untuk C++ string to upper\n", encoding="utf-8")
        (root / "punctuation.md").write_text("Bad \u2014 punctuation and \U0001F600 symbol\n", encoding="utf-8")
        (root / "clean.md").write_text("Clean English documentation only.\n", encoding="utf-8")
        language, punctuation = scan_root(root)
    language_ok = (
        len(language) == 1
        and language[0][0] == "bad.cpp"
        and language[0][1] == 1
        and language[0][2] == "untuk"
    )
    details = {entry[2] for entry in punctuation if entry[0] == "punctuation.md"}
    return language_ok and details == {"em dash", "emoji-like code point"}


def main() -> int:
    parser = argparse.ArgumentParser(description="Nevaarize language hygiene suite")
    parser.add_argument("--root", default=str(ROOT), help="Repository root to scan")
    args = parser.parse_args()
    root = Path(args.root).resolve()

    language, punctuation = scan_root(root)
    checks = [
        ("language hygiene scanner detects non-English and punctuation fixtures", self_test()),
        ("repository files contain no non-English prose markers", not language),
        ("repository files contain no em dash or emoji-like code points", not punctuation),
    ]

    passed = 0
    for label, ok in checks:
        if ok:
            passed += 1
            print(f"[PASS] {label}")
        else:
            print(f"[FAIL] {label}")
    if language:
        for path, line, terms, snippet in language[:16]:
            print(f"  {path}:{line}: non-English terms [{terms}]: {snippet}")
    if punctuation:
        for path, line, detail, snippet in punctuation[:16]:
            print(f"  {path}:{line}: {detail}: {snippet}")

    print("=" * 80)
    print(f"Summary: {passed}/{len(checks)} language hygiene checks passed")
    if passed == len(checks):
        print(f"[PASS] language hygiene suite: {passed}/{len(checks)} checks passed")
        return 0
    return 1


if __name__ == "__main__":
    sys.exit(main())
