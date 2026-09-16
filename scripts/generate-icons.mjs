import { copyFileSync, mkdirSync } from 'node:fs';
import { execFileSync } from 'node:child_process';
import { createRequire } from 'node:module';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';

const root = fileURLToPath(new URL('../', import.meta.url));
const icons = join(root, 'src-tauri', 'icons');
const staging = join(root, 'src-tauri', 'target', 'icon-export');
const require = createRequire(import.meta.url);
const cli = join(dirname(require.resolve('@tauri-apps/cli/package.json')), 'tauri.js');

// Tauri also exports mobile assets; keep only our Windows/macOS resources.
execFileSync(process.execPath, [cli, 'icon', join(icons, 'app-icon.png'), '-o', staging], {
  cwd: root,
  stdio: 'inherit',
});
mkdirSync(icons, { recursive: true });
const desktopIcons = [
  '32x32.png', '64x64.png', '128x128.png', '128x128@2x.png',
  'icon.png', 'icon.ico', 'icon.icns', 'StoreLogo.png',
  ...[30, 44, 71, 89, 107, 142, 150, 284, 310].map(size => `Square${size}x${size}Logo.png`),
];
for (const file of desktopIcons) {
  copyFileSync(join(staging, file), join(icons, file));
}
console.log(`Updated ${desktopIcons.length} desktop icon resources.`);
