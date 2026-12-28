// Render the add-provider gallery from @lobehub/icons-static-svg. See docs/provider-icons.md.
import {execFileSync} from 'node:child_process';
import {readFileSync, writeFileSync} from 'node:fs';
import {join} from 'node:path';

const source = process.argv[2];
if (!source || JSON.parse(readFileSync(join(source, 'package.json'), 'utf8')).version !== '1.107.0')
  throw new Error('Expected the extracted @lobehub/icons-static-svg 1.107.0 package directory');

const brands = [
  'claude', 'deepseek', 'fireworks', 'gemini', 'kimi', 'minimax', 'mistral', 'modelscope',
  'openrouter', 'qwen', 'siliconcloud', 'stepfun', 'tencent', 'together', 'volcengine', 'zhipu',
];
for (const brand of brands) {
  const svg = readFileSync(join(source, 'icons', brand + '-color.svg'), 'utf8');
  for (const dark of svg.includes('currentColor') ? [false, true] : [false]) {
    const input = dark ? svg.replace('<svg ', '<svg color="white" ') : svg;
    for (const scale of [1, 2]) {
      const size = String(22 * scale);
      const png = execFileSync('cairosvg', ['-f', 'png', '--output-width', size, '--output-height', size, '-'], {input});
      const name = 'brand_' + brand + '_color' + (dark ? '_dark' : '') + (scale > 1 ? '@2x' : '') + '.png';
      writeFileSync(new URL('../resources/images/' + name, import.meta.url), png);
    }
  }
}
