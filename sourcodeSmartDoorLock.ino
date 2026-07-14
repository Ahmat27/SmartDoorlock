/*
   SMART DOOR LOCK WITH FIREBASE INTEGRATION
   ESP32 + RFID RC522 + Servo SG90 + Active Buzzer + Reed Switch
*/

#include <SPI.h>
#include <MFRC522.h>
#include <ESP32Servo.h>
#include <WiFi.h>
#include <FirebaseESP32.h>

//================ WI-FI & FIREBASE CONFIG ==================
#define WIFI_SSID     "nadira"         // Ganti dengan SSID Wi-Fi kamu
#define WIFI_PASSWORD "12345678"     // Ganti dengan Password Wi-Fi kamu
#define FIREBASE_HOST "smartdoorlock-839ee-default-rtdb.firebaseio.com" 
#define FIREBASE_AUTH "Dhk7W0w5d7HWpZFUgksPTMP1Wr3VFVUPM8HR4hIU"

FirebaseData firebaseData;
FirebaseAuth auth;
FirebaseConfig config;
String lastStatusSent = "";

//================ PIN ==================
#define SS_PIN      5
#define RST_PIN     22

#define SERVO_PIN   13

#define LED_HIJAU   2`
#define LED_MERAH   4

#define BUZZER_PIN  15

#define REED_PIN    14

//=======================================
MFRC522 rfid(SS_PIN, RST_PIN);
Servo pintuServo;

// Posisi Servo
const int TERKUNCI = 0;
const int TERBUKA  = 50;

// UID Kartu yang diizinkan
String authorizedUID[] = {
  "F6B81986"
};

int jumlahUID = sizeof(authorizedUID) / sizeof(authorizedUID[0]);

// Status pintu
bool pintuTerbuka = false;
bool aksesValid = false;
bool alarmAktif = false;
bool pintuSudahDibuka = false;

unsigned long waktuAkses = 0;
const unsigned long batasWaktuBuka = 10000; // 10 detik

//================ FUNGSI TAMBAHAN FIREBASE ====================
void updateStatusFirebase(String status) {
  // Hanya mengirim data jika status berubah agar menghemat bandwidth
  if (status != lastStatusSent) {
    if (Firebase.setString(firebaseData, "/status_pintu", status)) {
      lastStatusSent = status;
    }
  }
}

void kirimRiwayatKeFirebase(String uid, String statusAkses) {
  FirebaseJson json;
  json.add("uid_kartu", uid);
  json.add("status", statusAkses);
  json.add("timestamp_alat", millis()); // Penanda waktu internal prototipe

  if (Firebase.pushJSON(firebaseData, "/riwayat_masuk", json)) {
    Serial.println("-> Log riwayat terkirim ke Firebase");
  } else {
    Serial.println("-> Gagal kirim log: " + firebaseData.errorReason());
  }
}

//================================================
void setup() {
  Serial.begin(115200);

  SPI.begin();
  rfid.PCD_Init();

  // Servo
  pintuServo.setPeriodHertz(50);
  pintuServo.attach(SERVO_PIN, 500, 2400);

  // posisi awal terkunci
  pintuServo.write(TERKUNCI);
  delay(1000);

  pinMode(LED_HIJAU, OUTPUT);
  pinMode(LED_MERAH, OUTPUT);
  pinMode(BUZZER_PIN, OUTPUT);
  pinMode(REED_PIN, INPUT_PULLUP);

  digitalWrite(LED_HIJAU, LOW);
  digitalWrite(LED_MERAH, LOW);
  digitalWrite(BUZZER_PIN, LOW);

  Serial.println("====================");
  Serial.println(" SMART DOOR LOCK ");
  Serial.println(" MENYAMBUNGKAN WI-FI ");
  Serial.println("====================");

  // Proses Koneksi Wi-Fi
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.println("\nWi-Fi Terhubung!");

  // Inisialisasi Firebase Connection (Versi Baru)
  config.host = FIREBASE_HOST;
  config.signer.tokens.legacy_token = FIREBASE_AUTH;

  Firebase.begin(&config, &auth);
  Firebase.reconnectWiFi(true);

  // Set Kondisi Awal Saat Alat Menyala
  updateStatusFirebase("AMAN");

  Serial.println("SISTEM SIAP. Tempelkan kartu RFID...");
}

//================================================
void loop() {
  //================================
  // Deteksi pembukaan paksa
  //================================
  if (!aksesValid && digitalRead(REED_PIN) == HIGH) {
    alarmAktif = true;
    digitalWrite(LED_MERAH, HIGH);
    digitalWrite(BUZZER_PIN, HIGH);
    Serial.println("!!! PINTU DIBUKA PAKSA !!!");
    
    // Kirim sinyal bahaya ke Firebase
    updateStatusFirebase("DIBUKA_PAKSA");
  } else {
    alarmAktif = false;
    digitalWrite(LED_MERAH, LOW);
    digitalWrite(BUZZER_PIN, LOW);
    
    // Jika tidak dibobol dan pintu posisi tertutup biasa, kembalikan status aman
    if (!pintuTerbuka) {
      updateStatusFirebase("AMAN");
    }
  }

  //========================================
  // Logika pintu setelah akses valid
  //========================================
  if (pintuTerbuka) {
    // Jika pintu sudah dibuka
    if (digitalRead(REED_PIN) == HIGH) {
      pintuSudahDibuka = true;
    }

    // Jika pintu BELUM pernah dibuka
    if (!pintuSudahDibuka) {
      // Tunggu maksimal 10 detik
      if (millis() - waktuAkses >= batasWaktuBuka) {
        Serial.println("Waktu habis, pintu dikunci");
        tutupPintu();
      }
    }
    // Jika pintu SUDAH pernah dibuka
    else {
      // Tunggu sampai pintu ditutup lagi
      if (digitalRead(REED_PIN) == LOW) {
        delay(500);
        Serial.println("Pintu ditutup");
        tutupPintu();
      }
    }
  }

  //================            ============
  // Baca RFID
  //============================
  if (!rfid.PICC_IsNewCardPresent()) {
    return;
  }

  if (!rfid.PICC_ReadCardSerial()) {
    return;
  }

  String uid = bacaUID();
  Serial.print("UID : ");
  Serial.println(uid);

  if (cekUID(uid)) {
    Serial.println("AKSES DITERIMA");
    
    // Kirim status akses diterima dan buat log riwayat ke Firebase
    updateStatusFirebase("TERBUKA");
    kirimRiwayatKeFirebase(uid, "AKSES_DITERIMA");

    if (!pintuTerbuka) {
      bukaPintu();
    }
  } else {
    Serial.println("AKSES DITOLAK");
    
    // Kirim log riwayat penolakan kartu ke Firebase
    kirimRiwayatKeFirebase(uid, "AKSES_DITOLAK");
    
    aksesDitolak();
  }

  rfid.PICC_HaltA();
  rfid.PCD_StopCrypto1();
}

//================================================
String bacaUID() {
  String UID = "";
  for (byte i = 0; i < rfid.uid.size; i++) {
    if (rfid.uid.uidByte[i] < 0x10) {
      UID += "0";
    }
    UID += String(rfid.uid.uidByte[i], HEX);
  }
  UID.toUpperCase();
  return UID;
}

//================================================
bool cekUID(String UID) {
  for (int i = 0; i < jumlahUID; i++) {
    if (UID == authorizedUID[i]) {
      return true;
    }
  }
  return false;
}

//================================================
void bukaPintu() {
  aksesValid = true;
  digitalWrite(LED_HIJAU, HIGH);

  // bunyi akses
  digitalWrite(BUZZER_PIN, HIGH);
  delay(150);
  digitalWrite(BUZZER_PIN, LOW);

  Serial.println("Membuka pintu");

  for (int pos = TERKUNCI; pos <= TERBUKA; pos++) {
    pintuServo.write(pos);
    delay(15);
  }

  waktuAkses = millis();
  pintuTerbuka = true;
  pintuSudahDibuka = false;

  Serial.println("Pintu Terbuka");
}

//================================================
void tutupPintu() {
  Serial.println("Mengunci pintu");

  for (int pos = TERBUKA; pos >= TERKUNCI; pos--) {
    pintuServo.write(pos);
    delay(15);
  }

  digitalWrite(LED_HIJAU, LOW);
  pintuTerbuka = false;
  aksesValid = false;

  // Kembalikan status menjadi AMAN setelah pintu terkunci kembali
  updateStatusFirebase("AMAN");
  Serial.println("Pintu Terkunci");
}

//================================================
void aksesDitolak() {
  digitalWrite(LED_MERAH, HIGH);
  digitalWrite(BUZZER_PIN, HIGH);
  delay(1000);
  digitalWrite(BUZZER_PIN, LOW);
  digitalWrite(LED_MERAH, LOW);
}