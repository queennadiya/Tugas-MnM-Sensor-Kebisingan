# Tugas-MnM-Sensor-Kebisingan (Arduino Uno)

Alat ini memantau tingkat kebisingan di lorong penginapan. Jika suara mulai keras, buzzer berbunyi pelan dengan jeda panjang (peringatan). Jika suara sangat keras, buzzer berbunyi lebih nyaring dengan jeda pendek. Tingkat suara dan pesan peringatan tampil di LCD 2x16. Batas kebisingan (threshold) diatur dengan potensiometer dan disimpan di EEPROM.

File program: `noise_monitor_uno.ino`

---

## 1. Komponen dan Pengkabelan

| Komponen | Pin Arduino Uno | Keterangan |
|---|---|---|
| Mic MAX4466 (OUT) | **A0** | Sinyal suara (analog) |
| Mic MAX4466 (VCC / GND) | **5V / GND** | Gunakan pin 5V, **bukan VIN** |
| Potensiometer (kaki tengah) | **A1** | Mengatur threshold. Kedua kaki luar ke 5V dan GND |
| Buzzer pasif (+) | **D9** (OC1A) | Lewat resistor 100 Ω. Kaki (−) ke GND |
| LCD I2C (SDA / SCL) | **A4 / A5** | Alamat I2C `0x27` |
| LCD I2C (VCC / GND) | **5V / GND** | |
| Tombol mute | **D2** (INT0) | Kaki lainnya ke GND (memakai pull-up internal) |

---

## 2. Alur Kerja Singkat

1. **Timer2** menghasilkan interupsi setiap 1 ms dan menandai bahwa saatnya mengambil sampel.
2. Program membaca mikrofon lewat **ADC** (8 kali per 1 ms) dan mencatat nilai terendah dan tertinggi selama 50 ms.
3. Selisih nilai tertinggi dan terendah (peak-to-peak) diubah menjadi persentase **level** 0–100%.
4. Level dibandingkan dengan **threshold** dari potensiometer untuk menentukan status: tenang, agak keras, atau terlalu keras.
5. Status menentukan pola bunyi **buzzer** (PWM Timer1) dan pesan di **LCD**.
6. Threshold dan jumlah kejadian "terlalu keras" disimpan di **EEPROM**. **Watchdog** me-reset board jika program macet.

---

## 3. Penjelasan Perhitungan

### 3.1 Pembacaan ADC dan tegangan

ADC Arduino Uno memiliki resolusi 10 bit (nilai 0–1023) dengan referensi 5 V.

```
Tegangan = nilai_ADC × 5 / 1023     (1 langkah ≈ 4,88 mV)
```

Dengan catu 5 V, keluaran MAX4466 diam di sekitar setengah tegangan, yaitu sekitar 2,5 V atau **nilai ADC ≈ 512**. Saat ada suara, sinyal bergetar naik dan turun di sekitar nilai tersebut. Semakin keras suara, semakin besar ayunannya.

### 3.2 Peak-to-peak (p2p)

Dalam satu jendela 50 ms (50 tick × 8 pembacaan = 400 sampel), program mencatat `mn` (terendah) dan `mx` (tertinggi):

```
p2p = mx − mn
```

Nilai p2p dipakai sebagai ukuran kekerasan suara karena tidak bergantung pada posisi tengah (bias) sinyal.

### 3.3 Pengurangan noise floor

Mikrofon tetap menghasilkan sedikit ayunan walaupun ruangan sunyi. Nilai ini (`NOISE_FLOOR`) dikurangkan:

```
p2p' = max(0, p2p − NOISE_FLOOR)
```

### 3.4 Konversi ke persen

```
pct = constrain( p2p' × 100 / (FULL_SCALE_P2P − NOISE_FLOOR), 0, 100 )
```

- `FULL_SCALE_P2P` adalah nilai p2p yang dianggap 100% (default 375).
- Semakin kecil `FULL_SCALE_P2P`, semakin sensitif alat ini.
- `constrain` menjaga hasil tetap di antara 0 dan 100.

### 3.5 Penghalusan (smoothing)

Agar tampilan dan status tidak melompat-lompat, dipakai filter eksponensial:

```
level = 0,5 × level_lama + 0,5 × pct
```

Level baru dihitung setiap 50 ms.

### 3.6 Threshold dari potensiometer

Nilai potensiometer dirata-ratakan dulu agar stabil, lalu dipetakan ke 10–100%:

```
potAvg    = (potAvg × 7 + nilai_baru) / 8
threshold = map(potAvg, 0, 1023, 10, 100)
```

Threshold hanya berubah jika selisihnya 2 poin atau lebih, supaya tidak bergetar.

### 3.7 Penentuan status

```
level ≥ threshold                 → status 2 (TERLALU KERAS)
level ≥ threshold × WARN_RATIO    → status 1 (agak keras / peringatan)
selain itu                        → status 0 (tenang)
```

`WARN_RATIO` default 0,70, artinya peringatan mulai di 70% dari threshold. Nilai 0,50 memberi jarak sekitar 6 dB antara peringatan dan batas keras, dan biasanya lebih nyaman dipakai.

Satu "kejadian keras" dihitung setiap kali status berpindah ke 2 dari status lain.

### 3.8 Estimasi dB

Level dalam persen bersifat **linear (amplitudo)**, sedangkan dB bersifat **logaritmik**:

```
dB = DB_AT_100 + 20 × log10(level / 100)
level% = 100 × 10^((dB − DB_AT_100) / 20)
```

`DB_AT_100` adalah tingkat suara sebenarnya (dalam dB, dari aplikasi di HP) ketika alat membaca 100%. Nilainya ditentukan saat kalibrasi.

Aturan praktis: setiap **separuh** nilai persen berarti **−6 dB**, dan setiap **10 kali** lebih kecil berarti **−20 dB**.

Contoh dengan `DB_AT_100 = 75`:

| Level | Selisih | Estimasi dB |
|---|---|---|
| 100% | 0 dB | 75 dB |
| 80% | −1,9 dB | ≈ 73 dB |
| 60% | −4,4 dB | ≈ 71 dB |
| 50% | −6,0 dB | 69 dB |
| 40% | −8,0 dB | 67 dB |
| 30% | −10,5 dB | ≈ 64,5 dB |
| 20% | −14,0 dB | 61 dB |
| 10% | −20,0 dB | 55 dB |

Nilai dB ini hanya perkiraan (sekitar ±3 dB). Mikrofon tidak memakai pembobotan A, noise floor dikurangkan sehingga suara yang sangat pelan terbaca kurang akurat, dan sinyal yang terpotong (clipping) tidak lagi mengikuti rumus.

### 3.9 Perhitungan Timer2 (interval 1 ms)

```
Frekuensi timer = 16.000.000 / 64 = 250.000 Hz
Interupsi       = 250.000 / (OCR2A + 1) = 250.000 / 250 = 1.000 Hz  → setiap 1 ms
```

### 3.10 Perhitungan PWM Timer1 (buzzer)

Timer1 berjalan pada mode Fast PWM 14 dengan prescaler 8, sehingga frekuensi timer = 16 MHz / 8 = 2 MHz.

```
top   = (F_CPU / 8 / frekuensi) − 1      → disimpan di ICR1 (menentukan frekuensi nada)
OCR1A = top × duty% / 100                → menentukan lebar pulsa (volume)
```

Contoh:

| Kondisi | Frekuensi | Duty | ICR1 (top) | OCR1A |
|---|---|---|---|---|
| Peringatan (pelan) | 1500 Hz | 5% | 1332 | 66 |
| Terlalu keras (nyaring) | 3000 Hz | 50% | 665 | 332 |

Duty 50% memberi volume terkeras pada buzzer pasif. Duty kecil membuat bunyi lebih pelan.

### 3.11 Kecepatan ADC

Prescaler ADC diubah ke 16 sehingga clock ADC = 16 MHz / 16 = 1 MHz. Satu konversi butuh 13 siklus, yaitu sekitar 13–16 µs (default Arduino sekitar 112 µs). Dengan kecepatan ini, 8 pembacaan per 1 ms bisa dilakukan sehingga puncak suara tertangkap lebih baik.

### 3.12 Pola bunyi buzzer

| Status | Nada | Duty | Panjang bunyi | Interval |
|---|---|---|---|---|
| 1 (agak keras) | 1500 Hz | 5% | 60 ms | 2000 ms |
| 2 (terlalu keras) | 3000 Hz | 50% | 150 ms | 300 ms |

Buzzer diam pada status 0 dan selama mode mute (30 detik setelah tombol ditekan).

---

## 4. Penjelasan Tiap Fungsi

### Interupsi

**`ISR(TIMER2_COMPA_vect)`**
Dipanggil otomatis oleh Timer2 setiap 1 ms. Fungsinya hanya mengisi `sampleFlag = true` supaya `loop()` tahu saatnya mengambil sampel. ISR dibuat sesingkat mungkin supaya tidak mengganggu program utama.

**`onButton()`**
Interupsi eksternal INT0 pada pin D2, aktif saat tombol ditekan (tepi turun). Fungsi ini memberi debounce 200 ms (mengabaikan pantulan sinyal tombol) lalu mengisi `btnFlag = true`. `loop()` kemudian mem-mute buzzer selama 30 detik.

### Buzzer (PWM)

**`buzzOn(freq, dutyPct)`**
Menyalakan nada. Menghitung `top` dari frekuensi, mengisi `ICR1` (frekuensi) dan `OCR1A` (duty), mereset counter `TCNT1`, lalu menyambungkan keluaran PWM ke pin D9 lewat bit `COM1A1`.

**`buzzOff()`**
Mematikan nada dengan memutus PWM dari pin D9 (menghapus bit `COM1A1`) dan memaksa pin ke LOW.

**`updateBuzzer()`**
Mesin status tanpa `delay()`. Fungsi ini memilih nada, interval, dan panjang bunyi sesuai status, dan memakai `millis()` untuk menentukan kapan bunyi mulai dan berhenti. Jika status 0 atau sedang mute, buzzer dimatikan.

### EEPROM

**`loadSettings()`**
Dipanggil saat boot. Membaca struktur `cfg` dari EEPROM alamat 0. Jika tanda `magic` bukan `0xA5` atau threshold di luar 10–100 (pertama kali dipakai atau data rusak), nilai default diisi: threshold 60 dan jumlah kejadian 0.

**`saveSettings()`**
Menulis `cfg` (threshold dan jumlah kejadian "terlalu keras") ke EEPROM. `EEPROM.put()` hanya menulis byte yang berubah. Di `loop()`, penyimpanan dibatasi paling sering 1 kali per menit untuk menjaga umur EEPROM, dan threshold baru disimpan hanya setelah knob diam selama 3 detik.

### Driver LCD (`MiniLCD`, tanpa library)

LCD memakai modul I2C PCF8574 dengan pemetaan bit: P0 = RS, P2 = EN, P3 = lampu latar, P4–P7 = D4–D7.

| Fungsi | Tugas |
|---|---|
| `w4(nib, rs)` | Mengirim 4 bit ke LCD dengan pulsa Enable (EN naik lalu turun) |
| `send(v, rs)` | Mengirim 1 byte sebagai dua nibble (atas lalu bawah). `rs=0` untuk perintah, `rs=1` untuk karakter |
| `cmd(c)` | Mengirim perintah ke LCD, dengan jeda ekstra untuk perintah clear/home |
| `init()` | Memulai I2C (`Wire.begin`), menjalankan urutan inisialisasi 4-bit, mengatur 2 baris, menyalakan tampilan, dan menghapus layar |
| `backlight()` | Menyalakan lampu latar |
| `clear()` | Menghapus layar |
| `setCursor(col, row)` | Memindahkan kursor ke kolom dan baris tertentu (baris 2 dimulai di alamat `0x40`) |
| `print(s)` | Menulis teks karakter demi karakter |

### Program utama

**`setup()`**
- Mengatur pin tombol (pull-up) dan pin buzzer.
- Mempercepat ADC (prescaler 16).
- Mengatur Timer1 untuk PWM buzzer (mode 14, prescaler 8).
- Mengatur Timer2 untuk interupsi 1 ms (mode CTC, prescaler 64, `OCR2A = 249`).
- Memasang interupsi tombol di INT0.
- Menyalakan LCD, memuat pengaturan dari EEPROM, dan menampilkannya di Serial Monitor.
- Mengaktifkan watchdog 4 detik: `wdt_enable(WDTO_4S)`.

**`loop()`** terdiri dari beberapa bagian:

1. **Sampling.** Saat `sampleFlag` aktif, program membaca mikrofon 8 kali, memperbarui `mn` dan `mx`. Setelah 50 tick, p2p dihitung, diubah ke persen, dihaluskan, lalu status ditentukan. Perpindahan ke status 2 menambah hitungan kejadian di EEPROM.
2. **Potensiometer.** Setiap 100 ms, pot dibaca (dengan satu pembacaan buangan karena pergantian kanal ADC), dirata-ratakan, dan dipetakan ke threshold 10–100%. Perubahan yang sudah stabil 3 detik ditandai untuk disimpan.
3. **Cetak serial.** Setiap 1 detik, mencetak `min`, `max`, `p2p`, `level`, estimasi `dB`, `thr`, dan `events` untuk kalibrasi.
4. **Tombol mute.** Jika `btnFlag` aktif, buzzer di-mute 30 detik.
5. **Buzzer dan LCD.** `updateBuzzer()` dijalankan terus, dan LCD diperbarui setiap 250 ms. Baris 1 menampilkan level dan threshold, baris 2 menampilkan pesan ("Quiet - OK", "Please be quiet", "TOO LOUD! QUIET!", atau "Muted").
6. **Penyimpanan EEPROM.** Jika ada data yang berubah dan sudah lewat 1 menit sejak penyimpanan terakhir, `saveSettings()` dipanggil.

`wdt_reset()` di awal setiap putaran `loop()` memberi tahu watchdog bahwa program masih berjalan. Jika `loop()` macet lebih dari 4 detik, Arduino otomatis di-reset.

---

## 5. Kalibrasi

1. Buka **Serial Monitor** dengan kecepatan **115200 baud**.
2. Pada ruangan sunyi, catat nilai `p2p`, lalu isi `NOISE_FLOOR` dengan angka yang sama atau sedikit di atasnya.
3. Putar trimmer gain pada MAX4466 sampai suara keras tidak membuat `min` mencapai 0 atau `max` mencapai 1023 (clipping).
4. Bunyikan suara yang sama keras dengan sekitar 75 dB (cek dengan aplikasi dB di HP) dekat mikrofon. Ubah `FULL_SCALE_P2P` sampai `level` menunjukkan sekitar 100%.
5. Bandingkan `dB~` di Serial Monitor dengan HP. Jika lebih rendah, naikkan `DB_AT_100`. Jika lebih tinggi, turunkan.
6. Putar potensiometer sampai threshold sesuai target.

Saran threshold untuk lorong penginapan:

| Waktu | Peringatan | Terlalu keras |
|---|---|---|
| Malam (sekitar 22.00–06.00) | ~55 dB | ~60–65 dB |
| Siang | ~64 dB | ~70 dB |

---

## 6. Parameter yang Bisa Diubah

| Parameter | Default | Fungsi |
|---|---|---|
| `FULL_SCALE_P2P` | 375 | p2p yang dianggap 100% (lebih kecil = lebih sensitif) |
| `NOISE_FLOOR` | 10 | p2p mikrofon saat ruangan sunyi |
| `WARN_RATIO` | 0,70 | Titik mulai peringatan relatif terhadap threshold |
| `DB_AT_100` | 75,0 | dB sebenarnya saat level 100% |
| `WINDOW_SAMPLES` | 50 | Panjang jendela pengukuran (ms) |
| `MUTE_MS` | 30000 | Lama mute setelah tombol ditekan (ms) |

---

## 7. Pemecahan Masalah

| Masalah | Kemungkinan penyebab dan solusi |
|---|---|
| Alat terlalu mudah berbunyi | Naikkan `NOISE_FLOOR`, turunkan gain MAX4466, atau naikkan threshold |
| Suara keras tidak terbaca | Naikkan gain, turunkan `FULL_SCALE_P2P`, dan periksa kabel OUT ke A0 |
| `min=0` atau `max=1023` | Sinyal terpotong. Turunkan gain pada MAX4466 |
| LCD kosong | Putar sekrup kontras di belakang LCD, cek alamat I2C (`0x27`), dan cek kabel SDA/SCL (A4/A5) |
| Board terus ter-reset | Pastikan memakai bootloader Optiboot (Uno terbaru). Bootloader lama bisa macet setelah reset watchdog |
| Daya dari VIN | Jangan menyambungkan komponen ke VIN. Gunakan pin **5V** |

Catatan: jangan memakai `tone()` pada program ini, karena `tone()` memakai Timer2 yang sudah dipakai untuk interupsi 1 ms.
