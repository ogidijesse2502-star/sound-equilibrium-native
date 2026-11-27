import 'app_store.dart';
import 'memory_web_store.dart';

AppStore createPlatformStoreImpl() => MemoryWebStore();
