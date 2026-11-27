import 'audio_engine_gateway.dart';
import 'audio_engine_factory_stub.dart'
    if (dart.library.ffi) 'audio_engine_factory_native.dart' as impl;

/// Platform-safe engine factory:
/// - On native Dart targets (Windows, Linux, macOS, Android, iOS): loads dart:ffi NativeFfiAudioEngine.
/// - On Flutter Web (where dart:ffi is unsupported): returns WebUnavailableAudioEngine without importing dart:ffi.
AudioEngineGateway createPlatformAudioEngine({String? overrideLibraryPath}) {
  return impl.createPlatformAudioEngineImpl(overrideLibraryPath: overrideLibraryPath);
}
