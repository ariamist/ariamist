// Run with Node.js and the cairosvg CLI after changing the master SVG.
// All generated files are checked in. Normal builds need neither tool.
import {execFileSync} from 'node:child_process';
import {copyFileSync, mkdirSync, readFileSync, writeFileSync} from 'node:fs';
import {fileURLToPath} from 'node:url';

process.chdir(fileURLToPath(new URL('../', import.meta.url)));
const svg = readFileSync('platform/linux/package/ariamist.svg', 'utf8');
const square = svg.replace(' rx="23"', '');
const mac = svg.replace('<rect ', '<g transform="translate(9 9) scale(.82)"><rect ')
               .replace('</svg>', '</g></svg>');
const png = (size, input = svg) => execFileSync('cairosvg',
  ['-f', 'png', '--output-width', size, '--output-height', size, '-'], {input});
const write = writeFileSync;
write('resources/images/ariamist.png', png(192));
mkdirSync('platform/windows/package/resources/images', {recursive: true});
copyFileSync('resources/images/ariamist.png', 'platform/windows/package/resources/images/ariamist.png');
write('platform/web/favicon.svg', svg);
write('platform/web/apple-touch-icon.png', png(180, square));

const ios = 'platform/ios/App/Assets.xcassets/AppIcon.appiconset/';
for (const {size, scale, filename} of JSON.parse(readFileSync(ios + 'Contents.json')).images) {
  write(ios + filename, png(parseFloat(size) * parseFloat(scale), square));
}

const android = 'platform/android/app/src/main/res/';
// Keep the mark inside the adaptive icon safe zone, with the background on a separate layer.
const [letter, mist] = [...svg.matchAll(/<path fill="[^"]+" d="([^"]+)"/g)].map(m => m[1]);
if (!letter || !mist) throw new Error('Expected the A and mist paths in the master SVG');
write(android + 'drawable/ic_launcher_foreground.xml', `<?xml version="1.0" encoding="utf-8"?>
<vector xmlns:android="http://schemas.android.com/apk/res/android"
    xmlns:aapt="http://schemas.android.com/aapt"
    android:width="108dp" android:height="108dp"
    android:viewportWidth="160" android:viewportHeight="160">
    <group android:translateX="30" android:translateY="30">
        <path android:fillColor="#F4FAFF" android:pathData="${letter}" />
        <path android:pathData="${mist}">
            <aapt:attr name="android:fillColor">
                <gradient android:startX="12" android:startY="80" android:endX="62" android:endY="44"
                    android:startColor="#4798FF" android:centerColor="#42DBEC" android:endColor="#9AFAE2" />
            </aapt:attr>
        </path>
    </group>
</vector>
`);
for (const [density, size] of Object.entries({mdpi: 48, hdpi: 72, xhdpi: 96, xxhdpi: 144, xxxhdpi: 192})) {
  write(android + 'mipmap-' + density + '/ic_launcher.png', png(size));
}

// The Windows icon directory points to independent PNGs at native shell sizes.
const sizes = [16, 24, 32, 48, 64, 128, 256];
const directory = Buffer.alloc(6 + 16 * sizes.length);
directory.writeUInt16LE(1, 2);
directory.writeUInt16LE(sizes.length, 4);
let offset = directory.length;
const images = sizes.map((size, i) => {
  const image = png(size);
  const base = 6 + i * 16;
  directory[base] = directory[base + 1] = size % 256;
  directory.writeUInt16LE(1, base + 4);
  directory.writeUInt16LE(32, base + 6);
  directory.writeUInt32LE(image.length, base + 8);
  directory.writeUInt32LE(offset, base + 12);
  offset += image.length;
  return image;
});
write('platform/windows/app.ico', Buffer.concat([directory, ...images]));

function chunk(type, bytes) {
  const header = Buffer.alloc(8);
  header.write(type);
  header.writeUInt32BE(bytes.length + 8, 4);
  return Buffer.concat([header, bytes]);
}
const macSizes = {icp4: 16, icp5: 32, icp6: 64, ic07: 128, ic08: 256, ic09: 512,
                  ic10: 1024, ic11: 32, ic12: 64, ic13: 256, ic14: 512};
const icons = Object.entries(macSizes).map(([type, size]) => chunk(type, png(size, mac)));
const toc = chunk('TOC ', Buffer.concat(icons.map(icon => icon.subarray(0, 8))));
write('platform/macos/AppIcon.icns', chunk('icns', Buffer.concat([toc, ...icons])));
