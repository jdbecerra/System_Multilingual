from fastapi import FastAPI, WebSocket, WebSocketDisconnect
import wave
import os
from datetime import datetime
import asyncio
import csv
import json
import time

import numpy as np
import whisper
import requests

app = FastAPI()

AUDIO_DIR = "audios"
METRICS_FILE = "metricas.csv"
SUMMARY_FILE = "resumen_metricas.csv"

SAMPLE_RATE = 16000
CHANNELS = 1
SAMPLE_WIDTH = 2

# ------------------------------- QWEN / OLLAMA -------------------------------

QWEN_MODEL = "qwen3:1.7b"
OLLAMA_URL = "http://127.0.0.1:11434/api/chat"

# ------------------------------- IDIOMAS -------------------------------

LANGUAGES = {
    "es": "Spanish",
    "en": "English",
    "pt": "Portuguese",
    "fr": "French",
    "de": "German",
    "it": "Italian"
}

os.makedirs(AUDIO_DIR, exist_ok=True)

# ------------------------------- ESTRUCTURA DE METRICAS -------------------------------

#
# Una entrada por segment_id. El ESP32 envia primero un JSON
# con los metadatos y luego el audio PCM binario.
#
# La latencia E2E se estima como:
#
#   tiempo ESP32 desde fin de voz hasta envio de metadatos
# + tiempo servidor desde recepcion de metadatos hasta ACK
#   de Flutter despues de dibujar la traduccion.
#
# De esta forma no necesitamos sincronizar relojes entre
# ESP32, PC y celular.
# -------------------------------

metrics = {}

# ------------------------------- GESTOR DE ESTUDIANTES -------------------------------

class StudentManager:

    def __init__(self):
        self.students = {}


    async def connect(
        self,
        student_id,
        language,
        websocket
    ):

        await websocket.accept()

        self.students[student_id] = {
            "websocket": websocket,
            "language": language
        }

        print(
            f"Estudiante conectado: "
            f"{student_id} -> {language}"
        )


    def disconnect(
        self,
        student_id
    ):

        if student_id in self.students:

            language = self.students[
                student_id
            ]["language"]

            del self.students[
                student_id
            ]

            print(
                f"Estudiante desconectado: "
                f"{student_id} -> {language}"
            )


    def snapshot(self):
        """
        Copia los estudiantes conectados en el instante en que
        llega el segmento. Esta lista se usa como denominador
        para la tasa de exito.
        """

        return {
            student_id: data["language"]
            for student_id, data in self.students.items()
        }


    async def send_translation_to_students(
        self,
        student_ids,
        segment_id,
        language,
        original_text,
        translated_text
    ):

        for student_id in student_ids:

            student = self.students.get(
                student_id
            )

            if student is None:
                # El estudiante estaba conectado cuando comenzo
                # el segmento, pero se desconecto antes del envio.
                # No recibira ACK y contara como fallo.
                continue

            try:

                await student[
                    "websocket"
                ].send_json({
                    "type": "translation",
                    "segment_id": segment_id,
                    "student_id": student_id,
                    "language": language,
                    "original": original_text,
                    "translation": translated_text
                })

            except Exception as error:

                print(
                    f"Error enviando segmento {segment_id} "
                    f"a {student_id}: {error}"
                )


student_manager = StudentManager()

# ------------------------------- UTILIDADES DE METRICAS -------------------------------

def _safe_round(value, digits=2):

    if value is None:
        return ""

    return round(
        float(value),
        digits
    )


def save_metrics():
    """Guarda una fila por segmento en metricas.csv."""

    fieldnames = [
        "segment_id",
        "duration_s",
        "segment_bytes",
        "total_audio_bytes",
        "total_voice_bytes",
        "vad_reduction_pct",
        "esp_pre_server_ms",
        "whisper_ms",
        "qwen_ms_total",
        "languages",
        "translations_attempted",
        "translation_acks",
        "success_segment_pct",
        "e2e_avg_ms",
        "e2e_min_ms",
        "e2e_max_ms",
        "forced_split"
    ]

    with open(
        METRICS_FILE,
        "w",
        newline="",
        encoding="utf-8-sig"
    ) as file:

        writer = csv.DictWriter(
            file,
            fieldnames=fieldnames
        )

        writer.writeheader()

        for segment_id in sorted(
            metrics.keys()
        ):

            data = metrics[
                segment_id
            ]

            expected = data.get(
                "expected_students",
                {}
            )

            acked = data.get(
                "acked_students",
                set()
            )

            attempted = len(
                expected
            )

            ack_count = len(
                acked
            )

            success_pct = ""

            if attempted > 0:
                success_pct = round(
                    ack_count / attempted * 100.0,
                    2
                )

            e2e_values = list(
                data.get(
                    "e2e_by_student_ms",
                    {}
                ).values()
            )

            qwen_total = sum(
                data.get(
                    "qwen_ms_by_language",
                    {}
                ).values()
            )

            writer.writerow({
                "segment_id": segment_id,
                "duration_s": _safe_round(
                    data.get("duration_s"),
                    3
                ),
                "segment_bytes": data.get(
                    "segment_bytes",
                    ""
                ),
                "total_audio_bytes": data.get(
                    "total_audio_bytes",
                    ""
                ),
                "total_voice_bytes": data.get(
                    "total_voice_bytes",
                    ""
                ),
                "vad_reduction_pct": _safe_round(
                    data.get("vad_reduction_pct")
                ),
                "esp_pre_server_ms": _safe_round(
                    data.get("esp_pre_server_ms")
                ),
                "whisper_ms": _safe_round(
                    data.get("whisper_ms")
                ),
                "qwen_ms_total": _safe_round(
                    qwen_total
                ),
                "languages": ",".join(
                    sorted(
                        set(
                            expected.values()
                        )
                    )
                ),
                "translations_attempted": attempted,
                "translation_acks": ack_count,
                "success_segment_pct": success_pct,
                "e2e_avg_ms": _safe_round(
                    sum(e2e_values) / len(e2e_values)
                    if e2e_values
                    else None
                ),
                "e2e_min_ms": _safe_round(
                    min(e2e_values)
                    if e2e_values
                    else None
                ),
                "e2e_max_ms": _safe_round(
                    max(e2e_values)
                    if e2e_values
                    else None
                ),
                "forced_split": data.get(
                    "forced_split",
                    False
                )
            })

    save_summary()


def save_summary():
    """
    Genera automaticamente el resumen de las tres metricas
    oficiales del proyecto.
    """

    all_e2e = []

    total_attempted = 0
    total_acks = 0

    valid_vad_rows = []

    for data in metrics.values():

        # Los segmentos cortados por el limite artificial de 5 s
        # no se usan para la latencia de fin de fala, porque no
        # representan un final real de voz.
        if not data.get(
            "forced_split",
            False
        ):

            all_e2e.extend(
                data.get(
                    "e2e_by_student_ms",
                    {}
                ).values()
            )

        expected = data.get(
            "expected_students",
            {}
        )

        acked = data.get(
            "acked_students",
            set()
        )

        total_attempted += len(
            expected
        )

        total_acks += len(
            acked
        )

        if (
            data.get("total_audio_bytes") is not None
            and
            data.get("total_voice_bytes") is not None
        ):
            valid_vad_rows.append(
                data
            )

    final_vad_reduction = None

    if valid_vad_rows:

        # total_audio_bytes y total_voice_bytes son acumulados en
        # el ESP32. El segmento de mayor ID contiene el ultimo valor.
        last = max(
            valid_vad_rows,
            key=lambda x: x["segment_id"]
        )

        total_audio = float(
            last.get(
                "total_audio_bytes",
                0
            )
        )

        total_voice = float(
            last.get(
                "total_voice_bytes",
                0
            )
        )

        if total_audio > 0:
            final_vad_reduction = (
                1.0 -
                total_voice / total_audio
            ) * 100.0

    success_rate = None

    if total_attempted > 0:
        success_rate = (
            total_acks /
            total_attempted
        ) * 100.0

    with open(
        SUMMARY_FILE,
        "w",
        newline="",
        encoding="utf-8-sig"
    ) as file:

        writer = csv.writer(
            file
        )

        writer.writerow([
            "metrica",
            "valor",
            "unidad"
        ])

        if all_e2e:

            writer.writerow([
                "Latencia E2E promedio",
                round(
                    sum(all_e2e) /
                    len(all_e2e),
                    2
                ),
                "ms"
            ])

            writer.writerow([
                "Latencia E2E minima",
                round(
                    min(all_e2e),
                    2
                ),
                "ms"
            ])

            writer.writerow([
                "Latencia E2E maxima",
                round(
                    max(all_e2e),
                    2
                ),
                "ms"
            ])

        if final_vad_reduction is not None:

            writer.writerow([
                "Reduccion de datos con VAD",
                round(
                    final_vad_reduction,
                    2
                ),
                "%"
            ])

        if success_rate is not None:

            writer.writerow([
                "Taxa de sucesso das traducoes",
                round(
                    success_rate,
                    2
                ),
                "%"
            ])


def register_translation_ack(
    segment_id,
    student_id
):

    data = metrics.get(
        segment_id
    )

    if data is None:

        print(
            f"ACK para segmento desconocido: "
            f"{segment_id}"
        )

        return

    expected = data.get(
        "expected_students",
        {}
    )

    if student_id not in expected:

        print(
            f"ACK de estudiante no esperado: "
            f"{student_id}, segmento {segment_id}"
        )

        return

    # Evita que un ACK duplicado altere los resultados.
    if student_id in data[
        "acked_students"
    ]:
        return

    data[
        "acked_students"
    ].add(
        student_id
    )

    server_elapsed_ms = (
        time.perf_counter()
        -
        data[
            "server_start_perf"
        ]
    ) * 1000.0

    # Aproximacion E2E:
    # fin real de voz -> envio de metadatos en ESP32
    # + recepcion de metadatos en servidor -> frame mostrado en Flutter
    e2e_ms = (
        float(
            data.get(
                "esp_pre_server_ms",
                0.0
            )
        )
        +
        server_elapsed_ms
    )

    data[
        "e2e_by_student_ms"
    ][student_id] = e2e_ms

    print()
    print("-------------------------------")
    print(
        f"ACK Flutter - segmento {segment_id}"
    )
    print(
        f"Estudiante: {student_id}"
    )
    print(
        f"Latencia E2E: {e2e_ms:.2f} ms"
    )
    print("-------------------------------")

    save_metrics()


# ------------------------------- WEBSOCKET DE ESTUDIANTES -------------------------------

@app.websocket(
    "/ws/student/{student_id}"
)
async def websocket_student(
    websocket: WebSocket,
    student_id: str,
    lang: str = "es"
):

    if lang not in LANGUAGES:
        lang = "es"

    await student_manager.connect(
        student_id,
        lang,
        websocket
    )

    try:

        while True:

            message = await websocket.receive_text()

            try:

                data = json.loads(
                    message
                )

                if (
                    data.get("type")
                    ==
                    "translation_ack"
                ):

                    segment_id = int(
                        data[
                            "segment_id"
                        ]
                    )

                    register_translation_ack(
                        segment_id,
                        student_id
                    )

                    print(
                        f"ACK recibido: "
                        f"segmento {segment_id}, "
                        f"estudiante {student_id}"
                    )

                else:

                    print(
                        f"Mensaje estudiante "
                        f"{student_id}: {message}"
                    )

            except json.JSONDecodeError:

                print(
                    f"Mensaje no JSON de "
                    f"{student_id}: {message}"
                )

    except WebSocketDisconnect:

        student_manager.disconnect(
            student_id
        )


# ------------------------------- WHISPER -------------------------------

print("Cargando Whisper...")

model = whisper.load_model(
    "base"
)

print("Whisper cargado")


# ------------------------------- HTTP -------------------------------

@app.get("/")
def root():

    return {
        "status": "Servidor Edge activo",
        "students_connected": len(
            student_manager.students
        ),
        "metrics_file": METRICS_FILE,
        "summary_file": SUMMARY_FILE
    }


# ------------------------------- TRANSCRIPCION -------------------------------

def transcribir(
    audio_data
):

    samples = np.frombuffer(
        audio_data,
        dtype=np.int16
    ).astype(
        np.float32
    )

    if len(samples) == 0:
        return ""

    samples -= np.mean(
        samples
    )

    samples /= 32768.0

    peak = np.max(
        np.abs(samples)
    )

    if peak > 0.001:

        gain = min(
            0.8 / peak,
            20.0
        )

        samples *= gain

    samples = np.clip(
        samples,
        -1.0,
        1.0
    )

    result = model.transcribe(
        samples,
        fp16=False,
        temperature=0,
        verbose=False
    )

    return result[
        "text"
    ].strip()


# ------------------------------- TRADUCCION CON QWEN -------------------------------

def traducir_qwen(
    texto,
    codigo_idioma
):

    idioma_destino = LANGUAGES.get(
        codigo_idioma,
        codigo_idioma
    )

    prompt = f"""
Translate the following classroom speech into {idioma_destino}.

Return only the translated text.
Do not explain the translation.
Do not add comments.
Preserve the original meaning.

Original text:
{texto}
"""

    payload = {
        "model": QWEN_MODEL,
        "messages": [
            {
                "role": "system",
                "content": (
                    "You are a professional "
                    "real-time classroom translator."
                )
            },
            {
                "role": "user",
                "content": prompt
            }
        ],
        "stream": False,
        "think": False,
        "options": {
            "temperature": 0.1
        }
    }

    response = requests.post(
        OLLAMA_URL,
        json=payload,
        timeout=120
    )

    response.raise_for_status()

    resultado = response.json()

    traduccion = resultado[
        "message"
    ][
        "content"
    ].strip()

    return traduccion


# ------------------------------- WEBSOCKET DEL ESP32 -------------------------------

@app.websocket(
    "/ws/audio"
)
async def websocket_audio(
    websocket: WebSocket
):

    await websocket.accept()

    print()
    print("-------------------------------")
    print("ESP32 conectado")
    print("-------------------------------")

    pending_metadata = None

    try:

        while True:

            message = await websocket.receive()

            if (
                message["type"]
                ==
                "websocket.disconnect"
            ):
                break

            # ------------------------------- MENSAJE DE TEXTO = METADATOS DEL SEGMENTO -------------------------------

            text_message = message.get(
                "text"
            )

            if text_message is not None:

                try:

                    data = json.loads(
                        text_message
                    )

                except json.JSONDecodeError:

                    print(
                        f"Texto ESP32: {text_message}"
                    )

                    continue

                if (
                    data.get("type")
                    !=
                    "segment_meta"
                ):
                    continue

                segment_id = int(
                    data[
                        "segment_id"
                    ]
                )

                pending_metadata = data

                expected_students = (
                    student_manager.snapshot()
                )

                metrics[
                    segment_id
                ] = {
                    "segment_id": segment_id,
                    "duration_s": data.get(
                        "duration_s"
                    ),
                    "segment_bytes": data.get(
                        "segment_bytes"
                    ),
                    "total_audio_bytes": data.get(
                        "total_audio_bytes"
                    ),
                    "total_voice_bytes": data.get(
                        "total_voice_bytes"
                    ),
                    "vad_reduction_pct": data.get(
                        "vad_reduction_pct"
                    ),
                    "esp_pre_server_ms": data.get(
                        "esp_pre_server_ms",
                        0.0
                    ),
                    "forced_split": bool(
                        data.get(
                            "forced_split",
                            False
                        )
                    ),
                    "server_start_perf": time.perf_counter(),
                    "whisper_ms": None,
                    "qwen_ms_by_language": {},
                    "expected_students": expected_students,
                    "acked_students": set(),
                    "e2e_by_student_ms": {}
                }

                print()
                print("-------------------------------")
                print(
                    f"Metadatos segmento {segment_id}"
                )
                print(
                    f"Duracion: "
                    f"{data.get('duration_s')} s"
                )
                print(
                    f"Reduccion VAD: "
                    f"{data.get('vad_reduction_pct')} %"
                )
                print(
                    f"Estudiantes esperados: "
                    f"{expected_students}"
                )
                print("-------------------------------")

                save_metrics()

                continue

            # ------------------------------- MENSAJE BINARIO = AUDIO PCM16 -------------------------------

            audio_data = message.get(
                "bytes"
            )

            if audio_data is None:
                continue

            if pending_metadata is None:

                print(
                    "Audio recibido sin metadatos. "
                    "Se ignora para evitar asociarlo "
                    "al segmento equivocado."
                )

                continue

            segment_id = int(
                pending_metadata[
                    "segment_id"
                ]
            )

            data_metric = metrics[
                segment_id
            ]

            print()
            print(
                f"Segmento {segment_id} recibido: "
                f"{len(audio_data)} bytes"
            )

            # ------------------------------- GUARDAR WAV -------------------------------

            timestamp = datetime.now().strftime(
                "%Y%m%d_%H%M%S_%f"
            )

            filename = os.path.join(
                AUDIO_DIR,
                (
                    f"segmento_{segment_id}_"
                    f"{timestamp}.wav"
                )
            )

            with wave.open(
                filename,
                "wb"
            ) as wav_file:

                wav_file.setnchannels(
                    CHANNELS
                )

                wav_file.setsampwidth(
                    SAMPLE_WIDTH
                )

                wav_file.setframerate(
                    SAMPLE_RATE
                )

                wav_file.writeframes(
                    audio_data
                )

            print(
                f"Guardado: {filename}"
            )

            # ACK temprano para mantener el comportamiento que ya
            # te funcionaba con el ESP32.
            await websocket.send_text(
                f"SEGMENTO_RECIBIDO:{segment_id}"
            )

            # ------------------------------- WHISPER -------------------------------

            print(
                "Transcribiendo..."
            )

            whisper_start = time.perf_counter()

            texto = await asyncio.to_thread(
                transcribir,
                audio_data
            )

            whisper_ms = (
                time.perf_counter()
                -
                whisper_start
            ) * 1000.0

            data_metric[
                "whisper_ms"
            ] = whisper_ms

            print(
                f"Transcripcion: {texto}"
            )

            print(
                f"Tiempo Whisper: "
                f"{whisper_ms:.2f} ms"
            )

            # Los estudiantes del snapshot forman el denominador
            # de la tasa de exito, incluso si Whisper o Qwen fallan.
            expected_students = data_metric[
                "expected_students"
            ]

            if not expected_students:

                print(
                    "No habia estudiantes conectados "
                    "al comenzar este segmento."
                )

                save_metrics()
                pending_metadata = None
                continue

            if not texto:

                print(
                    "Whisper no produjo texto. "
                    "El segmento quedara como entrega fallida."
                )

                save_metrics()
                pending_metadata = None
                continue

            # ------------------------------- AGRUPAR ESTUDIANTES POR IDIOMA -------------------------------

            students_by_language = {}

            for student_id, language in (
                expected_students.items()
            ):

                students_by_language.setdefault(
                    language,
                    []
                ).append(
                    student_id
                )

            print(
                f"Idiomas solicitados: "
                f"{set(students_by_language.keys())}"
            )

            # ------------------------------- TRADUCIR UNA SOLA VEZ POR IDIOMA -------------------------------

            for idioma, student_ids in (
                students_by_language.items()
            ):

                try:

                    print(
                        f"Traduciendo a {idioma}..."
                    )

                    qwen_start = time.perf_counter()

                    traduccion = await asyncio.to_thread(
                        traducir_qwen,
                        texto,
                        idioma
                    )

                    qwen_ms = (
                        time.perf_counter()
                        -
                        qwen_start
                    ) * 1000.0

                    data_metric[
                        "qwen_ms_by_language"
                    ][idioma] = qwen_ms

                    print(
                        f"Traduccion [{idioma}]: "
                        f"{traduccion}"
                    )

                    print(
                        f"Tiempo Qwen [{idioma}]: "
                        f"{qwen_ms:.2f} ms"
                    )

                    await (
                        student_manager
                        .send_translation_to_students(
                            student_ids,
                            segment_id,
                            idioma,
                            texto,
                            traduccion
                        )
                    )

                except Exception as error:

                    # Los estudiantes siguen en expected_students.
                    # Si la traduccion falla no habra ACK y por tanto
                    # se registrara como fallo de entrega.
                    print(
                        f"Error traduciendo a {idioma}: "
                        f"{error}"
                    )

            save_metrics()

            pending_metadata = None

    except WebSocketDisconnect:

        print(
            "ESP32 desconectado"
        )
