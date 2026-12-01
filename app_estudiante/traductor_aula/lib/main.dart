import 'dart:async';
import 'dart:convert';

import 'package:flutter/material.dart';
import 'package:web_socket_channel/web_socket_channel.dart';

void main() {
  runApp(const TraductorApp());
}

class TraductorApp extends StatelessWidget {
  const TraductorApp({super.key});

  @override
  Widget build(BuildContext context) {
    return MaterialApp(
      debugShowCheckedModeBanner: false,
      title: 'Traductor de Aula',
      theme: ThemeData(
        colorScheme: ColorScheme.fromSeed(seedColor: Colors.blue),
        useMaterial3: true,
      ),
      home: const TranslationPage(),
    );
  }
}

class TranslationPage extends StatefulWidget {
  const TranslationPage({super.key});

  @override
  State<TranslationPage> createState() => _TranslationPageState();
}

class _TranslationPageState extends State<TranslationPage> {
  // ------------------------------- CONFIGURACION -------------------------------

  static const String serverIp = '100.112.208.53';

  final String studentId = 'estudiante_flutter';

  String selectedLanguage = 'es';

  final Map<String, String> languages = {
    'es': 'Español',
    'en': 'English',
    'pt': 'Português',
    'fr': 'Français',
    'de': 'Deutsch',
    'it': 'Italiano',
  };

  WebSocketChannel? channel;

  StreamSubscription? subscription;

  bool connected = false;

  String originalText = '';

  String translatedText = '';

  String statusText = 'Desconectado';

  // ------------------------------- INICIO -------------------------------

  @override
  void initState() {
    super.initState();

    connectWebSocket();
  }

  // ------------------------------- CONECTAR WEBSOCKET -------------------------------

  Future<void> connectWebSocket() async {
    await disconnectWebSocket();

    final uri = Uri.parse(
      'ws://$serverIp:8000'
      '/ws/student/$studentId'
      '?lang=$selectedLanguage',
    );

    setState(() {
      statusText = 'Conectando...';
      connected = false;
    });

    try {
      channel = WebSocketChannel.connect(uri);

      // Esperar a que se complete
      // la conexión WebSocket.

      await channel!.ready;

      setState(() {
        connected = true;
        statusText = 'Conectado';
      });

      subscription = channel!.stream.listen(
        (message) {
          processMessage(message);
        },

        onError: (error) {
          setState(() {
            connected = false;
            statusText = 'Error de conexión';
          });

          debugPrint('WebSocket error: $error');
        },

        onDone: () {
          if (mounted) {
            setState(() {
              connected = false;
              statusText = 'Desconectado';
            });
          }
        },
      );
    } catch (error) {
      setState(() {
        connected = false;
        statusText = 'No se pudo conectar';
      });

      debugPrint('Error conectando: $error');
    }
  }

  // ------------------------------- PROCESAR MENSAJE DEL SERVIDOR -------------------------------

  void processMessage(dynamic message) {
    try {
      final data = jsonDecode(message.toString());

      if (data['type'] == 'translation') {
        final int segmentId = (data['segment_id'] as num).toInt();

        setState(() {
          originalText = data['original'] ?? '';

          translatedText = data['translation'] ?? '';
        });

        // El ACK se envia despues del siguiente frame.
        // De esta forma el servidor confirma que Flutter
        // ya tuvo la oportunidad de dibujar la traduccion.
        WidgetsBinding.instance.addPostFrameCallback((_) {
          if (!mounted) {
            return;
          }

          sendTranslationAck(segmentId);
        });
      }
    } catch (error) {
      debugPrint('Error procesando JSON: $error');
    }
  }

  // ------------------------------- ACK DE TRADUCCION MOSTRADA -------------------------------

  void sendTranslationAck(int segmentId) {
    if (channel == null || !connected) {
      return;
    }

    final ack = {'type': 'translation_ack', 'segment_id': segmentId};

    channel!.sink.add(jsonEncode(ack));

    debugPrint('ACK enviado para segmento $segmentId');
  }

  // ------------------------------- DESCONECTAR -------------------------------

  Future<void> disconnectWebSocket() async {
    await subscription?.cancel();

    subscription = null;

    await channel?.sink.close();

    channel = null;
  }

  // ------------------------------- CAMBIAR IDIOMA -------------------------------

  Future<void> changeLanguage(String language) async {
    setState(() {
      selectedLanguage = language;

      originalText = '';

      translatedText = '';
    });

    // Reconectamos usando
    // ?lang=xx

    await connectWebSocket();
  }

  // ------------------------------- CERRAR -------------------------------

  @override
  void dispose() {
    subscription?.cancel();

    channel?.sink.close();

    super.dispose();
  }

  // ------------------------------- INTERFAZ -------------------------------

  @override
  Widget build(BuildContext context) {
    return Scaffold(
      appBar: AppBar(title: const Text('Traductor de Aula')),

      body: Padding(
        padding: const EdgeInsets.all(20),

        child: Column(
          crossAxisAlignment: CrossAxisAlignment.stretch,

          children: [
            // ------------------------------- ESTADO -------------------------------
            Row(
              children: [
                Icon(
                  connected ? Icons.circle : Icons.circle_outlined,

                  size: 16,

                  color: connected ? Colors.green : Colors.red,
                ),

                const SizedBox(width: 8),

                Text(statusText),
              ],
            ),

            const SizedBox(height: 25),

            // ------------------------------- IDIOMA -------------------------------
            const Text(
              'Idioma de traducción',
              style: TextStyle(fontWeight: FontWeight.bold),
            ),

            const SizedBox(height: 8),

            DropdownButtonFormField<String>(
              value: selectedLanguage,

              decoration: const InputDecoration(border: OutlineInputBorder()),

              items: languages.entries.map((entry) {
                return DropdownMenuItem(
                  value: entry.key,
                  child: Text(entry.value),
                );
              }).toList(),

              onChanged: (value) {
                if (value != null) {
                  changeLanguage(value);
                }
              },
            ),

            const SizedBox(height: 30),

            // ------------------------------- ORIGINAL -------------------------------
            const Text(
              'Texto original',
              style: TextStyle(fontSize: 16, fontWeight: FontWeight.bold),
            ),

            const SizedBox(height: 10),

            Container(
              padding: const EdgeInsets.all(15),

              decoration: BoxDecoration(
                border: Border.all(color: Colors.grey),

                borderRadius: BorderRadius.circular(10),
              ),

              child: Text(
                originalText.isEmpty
                    ? 'Esperando al profesor...'
                    : originalText,

                style: const TextStyle(fontSize: 17),
              ),
            ),

            const SizedBox(height: 30),

            // ------------------------------- TRADUCCION -------------------------------
            const Text(
              'Traducción',
              style: TextStyle(fontSize: 16, fontWeight: FontWeight.bold),
            ),

            const SizedBox(height: 10),

            Container(
              padding: const EdgeInsets.all(15),

              decoration: BoxDecoration(
                border: Border.all(color: Colors.blue),

                borderRadius: BorderRadius.circular(10),
              ),

              child: Text(
                translatedText.isEmpty
                    ? 'Esperando traducción...'
                    : translatedText,

                style: const TextStyle(fontSize: 20),
              ),
            ),
          ],
        ),
      ),
    );
  }
}
