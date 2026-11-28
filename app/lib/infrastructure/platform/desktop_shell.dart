import 'desktop_shell_stub.dart' if (dart.library.io) 'desktop_shell_io.dart';

/// Platform-safe desktop file/folder helper (no-op on Flutter Web).
Future<bool> openFolderInFileManager(String directoryPath) =>
    openFolderInFileManagerImpl(directoryPath);

Future<bool> revealFileInFileManager(String filePath) =>
    revealFileInFileManagerImpl(filePath);

Future<bool> openFileWithDefaultApp(String filePath) =>
    openFileWithDefaultAppImpl(filePath);
