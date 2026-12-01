# System Multilingual

Prototype of an **IoT and Edge Computing-based speech translation system for multilingual classrooms**.

The system captures the professor's voice using an **ESP32-S3** connected to a **WM8960 Audio Board**, detects voice activity using **Voice Activity Detection (VAD)**, and sends the audio segments through Wi-Fi to a local Edge server.

The Edge server uses **Whisper** for Speech-to-Text and **Qwen3**, running locally through **Ollama**, for language translation. The translated text is then sent to a mobile application developed with **Flutter**, where each student can select the desired language.

---

## System Architecture

```text
Professor
   |
   v
WM8960 Audio Board
   |
   | I2S
   v
ESP32-S3
   |
   | Wi-Fi / WebSocket
   v
Edge Server
FastAPI
   |
   +--> Whisper
   |    Speech-to-Text
   |
   +--> Qwen3 / Ollama
   |    Translation
   |
   v
Flutter Application
   |
   v
Student
```

---

# Repository Structure

```text
System_Multilingual/
│
├── translation_project/
│   └── main/
│       ├── main.c
│       ├── CMakeLists.txt
│       └── idf_component.yml
│
├── servidor_edge/
│   └── main.py
│
├── app_estudiante/
│   └── traductor_aula/
│       └── lib/
│           └── main.dart
│
├── .gitignore
└── README.md
```

The project is divided into three main modules:

1. `translation_project` — ESP32-S3 firmware.
2. `servidor_edge` — Local Edge server.
3. `app_estudiante` — Flutter mobile application.

---

# 1. ESP32-S3 Firmware

Folder:

```text
translation_project/
```

Main source file:

```text
translation_project/main/main.c
```

This file contains the implementation responsible for:

- WM8960 configuration;
- I2C communication;
- I2S audio acquisition;
- audio buffering;
- Voice Activity Detection (VAD);
- audio segmentation;
- Wi-Fi connection;
- WebSocket communication;
- transmission of audio segments;
- collection of information used for experimental metrics.

## Main Audio Parameters

The main audio configuration can be modified in:

```text
translation_project/main/main.c
```

Example:

```c
#define SAMPLE_RATE 16000
#define BUFFER_FRAMES 512
#define MAX_SEGMENT_SECONDS 5
```

The prototype was configured with:

- sample rate: **16 kHz**;
- resolution: **16 bits**;
- mono audio;
- maximum segment duration: **5 seconds**.

---

## VAD Configuration

The VAD thresholds depend on the acoustic conditions of the environment.

For a relatively quiet indoor environment:

```c
#define VAD_START_THRESHOLD 80
#define VAD_STOP_THRESHOLD 40
```

For an environment with a higher noise level:

```c
#define VAD_START_THRESHOLD 160
#define VAD_STOP_THRESHOLD 80
```

These values correspond to **digital PCM amplitude units** and do not represent decibels.

The thresholds should be calibrated according to the environment where the prototype will be used.

---

## Wi-Fi Configuration

Before compiling the ESP32-S3 firmware, configure the Wi-Fi network in:

```text
translation_project/main/main.c
```

Example:

```c
#define WIFI_SSID "YOUR_WIFI_SSID"
#define WIFI_PASS "YOUR_WIFI_PASSWORD"
```

For security reasons, do not publish real Wi-Fi credentials in a public repository.

---

## Edge Server Address

The ESP32-S3 must know the IP address of the computer running the Edge server.

Example:

```c
#define WEBSOCKET_URI "ws://SERVER_IP:8000/ws/audio"
```

Example using a local IP:

```c
#define WEBSOCKET_URI "ws://192.168.1.100:8000/ws/audio"
```

If the computer receives a new IP address from the router, this value must be updated.

---

## WM8960 Connections

The prototype uses the following connections:

| WM8960 | ESP32-S3 | Function |
|---|---|---|
| VCC | 3V3 | Power |
| GND | GND | Ground |
| SDA | GPIO 8 | I2C SDA |
| SCL | GPIO 9 | I2C SCL |
| CLK | GPIO 4 | I2S BCLK |
| WS | GPIO 5 | I2S WS |
| TXSDA | GPIO 6 | I2S Audio Data |
| RXSDA | NC | Not connected |

---

## ESP-IDF Requirements

The firmware was developed using **ESP-IDF**.

Install ESP-IDF following the official Espressif documentation or through the ESP-IDF extension for Visual Studio Code.

Verify the installation:

```bash
idf.py --version
```

Go to the ESP32 project folder:

```bash
cd translation_project
```

Set the target:

```bash
idf.py set-target esp32s3
```

Configure the project if necessary:

```bash
idf.py menuconfig
```

Compile:

```bash
idf.py build
```

Flash the board:

```bash
idf.py flash
```

Open the serial monitor:

```bash
idf.py monitor
```

It is also possible to flash and monitor using:

```bash
idf.py flash monitor
```

To exit the monitor:

```text
Ctrl + ]
```

---

# 2. Edge Server

Folder:

```text
servidor_edge/
```

Main file:

```text
servidor_edge/main.py
```

This file contains the implementation responsible for:

- receiving WebSocket connections;
- receiving audio segments from the ESP32-S3;
- temporarily storing audio files;
- Speech-to-Text using Whisper;
- language processing and translation using Qwen3;
- communication with Ollama;
- student connection management;
- language-based translation distribution;
- reception of Flutter ACK messages;
- collection of experimental metrics.

---

## Python Requirements

Python must be installed on the computer used as the Edge server.

The project was developed using Python 3.

Check the installation:

```bash
python --version
```

Go to the server folder:

```bash
cd servidor_edge
```

It is recommended to create a virtual environment:

```bash
python -m venv .venv
```

Activate it on Windows:

```bash
.venv\Scripts\activate
```

Install the main Python dependencies:

```bash
pip install fastapi uvicorn numpy requests websockets openai-whisper
```

Depending on the environment, Whisper may also require **PyTorch** and **FFmpeg**.

If a `requirements.txt` file is included in the repository, use:

```bash
pip install -r requirements.txt
```

---

## Whisper

Whisper is used for automatic speech recognition.

The model is loaded from:

```text
servidor_edge/main.py
```

Changing the Whisper model can affect:

- recognition accuracy;
- memory usage;
- inference time;
- total system latency.

Larger models generally require more processing resources.

---

## Ollama Installation

The translation model is executed locally using **Ollama**.

After installing Ollama, verify it with:

```bash
ollama --version
```

Download the Qwen3 model used in the project:

```bash
ollama pull qwen3:1.7b
```

Check the installed models:

```bash
ollama list
```

The server uses:

```python
QWEN_MODEL = "qwen3:1.7b"
```

The default Ollama endpoint is:

```python
http://127.0.0.1:11434/api/chat
```

If Ollama is running on another computer or port, this address must be modified in:

```text
servidor_edge/main.py
```

---

## Starting the Edge Server

Make sure Ollama is running.

Then start FastAPI:

```bash
uvicorn main:app --host 0.0.0.0 --port 8000
```

The option:

```text
--host 0.0.0.0
```

allows other devices on the local network to connect to the server.

The default port used by the project is:

```text
8000
```

---

# 3. Flutter Student Application

Flutter project folder:

```text
app_estudiante/traductor_aula/
```

Main application file:

```text
app_estudiante/traductor_aula/lib/main.dart
```

This file contains the main implementation responsible for:

- connecting to the Edge server;
- selecting the target language;
- receiving the original transcription;
- receiving the translated text;
- displaying the translation;
- sending an ACK after the translation is displayed.

---

## Flutter Requirements

Install Flutter and verify the environment:

```bash
flutter doctor
```

Go to the Flutter project folder:

```bash
cd app_estudiante/traductor_aula
```

Install the dependencies:

```bash
flutter pub get
```

Connect an Android smartphone or start an emulator.

Check the available devices:

```bash
flutter devices
```

Run the application:

```bash
flutter run
```

---

## Edge Server IP

Before running the application, configure the Edge server IP address in:

```text
app_estudiante/traductor_aula/lib/main.dart
```

Example:

```dart
final String serverIp = '192.168.1.100';
```

This must correspond to the IP address of the computer running FastAPI.

The ESP32-S3 and Flutter application must point to the same server.

---

## Supported Languages

The application currently contains the following languages:

```dart
final Map<String, String> languages = {
  'es': 'Español',
  'en': 'English',
  'pt': 'Português',
  'fr': 'Français',
  'de': 'Deutsch',
  'it': 'Italiano',
};
```

The prototype therefore supports six configured target languages:

- Spanish;
- English;
- Portuguese;
- French;
- German;
- Italian.

Additional languages can be added by modifying the language map and ensuring that the server also handles the corresponding language code.

---

# Important Files

The three main files to review or modify are:

| Module | Main File | Main Function |
|---|---|---|
| ESP32-S3 | `translation_project/main/main.c` | Audio acquisition, VAD, segmentation and transmission |
| Edge Server | `servidor_edge/main.py` | Whisper, Qwen3, WebSocket, students and metrics |
| Flutter | `app_estudiante/traductor_aula/lib/main.dart` | User interface, languages, WebSocket and ACK |

---

# Main Parameters to Configure

## ESP32-S3

File:

```text
translation_project/main/main.c
```

Important parameters:

```text
Wi-Fi SSID
Wi-Fi password
Server IP
SAMPLE_RATE
BUFFER_FRAMES
MAX_SEGMENT_SECONDS
VAD_START_THRESHOLD
VAD_STOP_THRESHOLD
```

---

## Edge Server

File:

```text
servidor_edge/main.py
```

Important parameters:

```text
Whisper model
QWEN_MODEL
Ollama API address
Supported language configuration
Server port
```

---

## Flutter

File:

```text
app_estudiante/traductor_aula/lib/main.dart
```

Important parameters:

```text
serverIp
studentId
selectedLanguage
languages
```

---

# Network Configuration

For the prototype to operate correctly, the three devices should be connected to the same local network:

```text
                    Local Wi-Fi Network

ESP32-S3  ───────────────┐
                         │
Edge Server PC ──────────┼── Router / Access Point
                         │
Smartphone ──────────────┘
```

The Edge server computer must accept incoming connections on port:

```text
8000
```

The operating system firewall may need to be configured to allow these connections.

---

# Recommended Execution Order

The recommended startup sequence is:

1. Connect the PC, ESP32-S3 and smartphone to the same Wi-Fi network.
2. Check the local IP address of the Edge server computer.
3. Update the server IP in `translation_project/main/main.c`.
4. Update the server IP in `app_estudiante/traductor_aula/lib/main.dart`.
5. Start Ollama.
6. Verify that `qwen3:1.7b` is available.
7. Start the FastAPI Edge server.
8. Start the Flutter application.
9. Select the translation language.
10. Turn on or reset the ESP32-S3.
11. Verify the WebSocket connections.
12. Start the voice tests.

The communication flow should be:

```text
Professor
   ↓
ESP32-S3 + WM8960
   ↓
VAD + Segmentation
   ↓
Wi-Fi / WebSocket
   ↓
FastAPI
   ↓
Whisper
   ↓
Qwen3
   ↓
Flutter
   ↓
Student
```

---

# Experimental Evaluation

The prototype was evaluated using **44 experimental executions**.

Three main metrics were considered:

### End-to-End Latency

Time between the end of the speech detected by the ESP32-S3 and the presentation of the translated text in the Flutter application.

### Data Reduction Using VAD

```text
Reduction =
(1 - transmitted_bytes / captured_bytes) × 100
```

### Translation Success Rate

```text
Success Rate =
confirmed_translations / attempted_translations × 100
```

The experimental results were:

| Metric | Result |
|---|---:|
| Minimum latency | 11.91 s |
| Average latency | 14.78 s |
| Maximum latency | 17.66 s |
| Data reduction using VAD | 39.6% |
| Data transmitted | 60.4% |
| Translation success rate | 75% |

---

# Current Limitations

The prototype demonstrated the functional integration of the proposed architecture.

However, the current processing time does not allow continuous real-time operation.

During prolonged speech, the ESP32-S3 can generate new audio segments while the Edge server is still processing previous segments. This can result in:

- accumulation of audio segments in a processing queue;
- progressive increase in latency;
- delayed translations;
- possible saturation of the processing pipeline.

The main improvement opportunities include:

- reducing Whisper inference time;
- reducing translation inference time;
- parallel or asynchronous processing;
- improved audio queue management;
- evaluation of different segment durations;
- automatic VAD threshold calibration.

---

# Security Notes

Do not upload real credentials to a public repository.

Before committing, check:

```text
Wi-Fi password
API keys
private tokens
credentials
private IP configuration if necessary
```

Recommended placeholders:

```c
#define WIFI_SSID "YOUR_WIFI_SSID"
#define WIFI_PASS "YOUR_WIFI_PASSWORD"
```

---

# Author

**Jhonatan David Becerra Gonzalez**

Universidade Estadual de Campinas — UNICAMP  
IA376O — 2026
