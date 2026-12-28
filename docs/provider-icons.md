# Provider icons

The monochrome SVGs in `resources/images/brand_*.svg` come from [Lobe Icons](https://github.com/lobehub/lobe-icons), package `@lobehub/icons-static-svg` version 1.107.0. The resource build uses fixed 24-unit dimensions, monochrome paths and expanded arc commands for HuxerUI compatibility.
The add-provider gallery uses the color variants from the same [Lobe Icons SVG package](https://www.npmjs.com/package/@lobehub/icons-static-svg/v/1.107.0). The gallery uses the Claude and Kimi product marks for their respective presets. Kimi uses separate light and dark foregrounds. Brands without a color variant use the monochrome mark in the theme foreground. Brand names and trademarks belong to their respective owners.

To regenerate the checked-in 22 px and 44 px PNGs, run the following from the repository root with Node.js, npm and the CairoSVG CLI. Normal builds use the packaged assets offline.

```sh
icons_dir=$(mktemp -d)
npm pack --ignore-scripts --pack-destination "$icons_dir" @lobehub/icons-static-svg@1.107.0
tar -xzf "$icons_dir"/lobehub-icons-static-svg-1.107.0.tgz -C "$icons_dir"
node tools/provider-icons.mjs "$icons_dir/package"
```

MIT License

Copyright (c) 2023 LobeHub

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
