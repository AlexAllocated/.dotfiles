# Source and dataset attribution

The reusable C renderer, transport, native host and Wine adapter are licensed
under LGPL-2.1-or-later. The Windows exercise client derives from the preserved
AMPS proof client, which is MIT licensed. Wine patches retain Wine's existing
copyright notices and licensing. New code was developed with AI assistance for
Alex's review; these files are not an assertion of human-only authorship.

The default HRTF measurements are by **Bill Gardner and Keith Martin, MIT Media
Laboratory**, _HRTF Measurements of a KEMAR Dummy-Head Microphone_ (1994),
Perceptual Computing Technical Report 280. Copyright 1994 MIT Media Laboratory.
The authors' [distribution page](https://sound.media.mit.edu/resources/KEMAR.html)
permits research and commercial use with author citation. This dataset's terms
are separate from the similarly named MIT software license. The SOFA conversion
contains a generic missing-license attribute; the original authors' statement
supplies the attribution requirement.

The input is `MIT_KEMAR_normal_pinna.sofa` supplied by libmysofa 1.3.4, SHA-256
`2768ac841213a7ae11d1ea7fd0f25a69b39216102dc5dd913ea6ba0f0dc57e28`.
The generator uses libmysofa outside audio callbacks, resamples to 48 kHz,
incorporates SOFA delays, and produces a 266-direction grid with 559 FIR taps.
Directions below the original measured elevation range are approximations.
Generated coefficients retain this dataset attribution. No Dolby or DTS codec,
dataset or renderer is incorporated.

Client2 declarations follow the documented Microsoft SDK ABI. PipeWire host
integration follows PipeWire's documented stream API. Neither SDK documentation
nor a successful Wine run substitutes for a native Windows comparison.
