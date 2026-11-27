import 'audio_engine_gateway.dart';
import 'native_ffi_engine.dart';

AudioEngineGateway createPlatformAudioEngineImpl({String? overrideLibraryPath}) {
  return NativeFfiAudioEngine(overrideLibraryPath: overrideLibraryPath);
}
