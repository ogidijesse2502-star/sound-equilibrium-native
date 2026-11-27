import 'app_store.dart';
import 'store_factory_stub.dart'
    if (dart.library.io) 'store_factory_io.dart' as impl;

/// Platform-safe store factory:
/// - Native targets (dart:io): LocalJsonStore backed by app-data & local recording directories.
/// - Flutter Web: MemoryWebStore without importing dart:io.
AppStore createPlatformStore() => impl.createPlatformStoreImpl();
