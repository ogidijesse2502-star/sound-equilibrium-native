import 'audio_engine_gateway.dart';
import 'web_unavailable_audio_engine.dart';

AudioEngineGateway createPlatformAudioEngineImpl({String? overrideLibraryPath}) {
  return WebUnavailableAudioEngine();
}
