import 'dart:io';

Future<bool> openFolderInFileManagerImpl(String directoryPath) async {
  try {
    final dir = Directory(directoryPath);
    if (!await dir.exists()) {
      await dir.create(recursive: true);
    }
    if (Platform.isWindows) {
      await Process.start('explorer.exe', [dir.path], mode: ProcessStartMode.detached);
      return true;
    }
    if (Platform.isMacOS) {
      await Process.start('open', [dir.path], mode: ProcessStartMode.detached);
      return true;
    }
    if (Platform.isLinux) {
      await Process.start('xdg-open', [dir.path], mode: ProcessStartMode.detached);
      return true;
    }
    return false;
  } catch (_) {
    return false;
  }
}

Future<bool> revealFileInFileManagerImpl(String filePath) async {
  try {
    final file = File(filePath);
    if (!await file.exists()) return false;
    if (Platform.isWindows) {
      await Process.start(
        'explorer.exe',
        ['/select,${file.path}'],
        mode: ProcessStartMode.detached,
      );
      return true;
    }
    return openFolderInFileManagerImpl(file.parent.path);
  } catch (_) {
    return false;
  }
}

Future<bool> openFileWithDefaultAppImpl(String filePath) async {
  try {
    final file = File(filePath);
    if (!await file.exists()) return false;
    if (Platform.isWindows) {
      await Process.start(
        'cmd',
        ['/c', 'start', '', file.path],
        mode: ProcessStartMode.detached,
      );
      return true;
    }
    if (Platform.isMacOS) {
      await Process.start('open', [file.path], mode: ProcessStartMode.detached);
      return true;
    }
    if (Platform.isLinux) {
      await Process.start('xdg-open', [file.path], mode: ProcessStartMode.detached);
      return true;
    }
    return false;
  } catch (_) {
    return false;
  }
}
