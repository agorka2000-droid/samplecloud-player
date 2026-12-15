# Third-party code

SampleCloud Player itself is MIT-licensed (`LICENSE`). It is built from the following projects;
binary releases must carry their license texts.

| Component | Where | License |
|---|---|---|
| [sfizz](https://github.com/sfztools/sfizz) (fork: [agorka2000-droid/sfizz](https://github.com/agorka2000-droid/sfizz)) | `external/sfizz` | BSD 2-Clause |
| Abseil | `external/sfizz/external/abseil-cpp` | Apache-2.0 |
| ghc::filesystem | `external/sfizz/external/filesystem` | MIT |
| SIMDe | `external/sfizz/external/simde` | MIT |
| invoke.hpp | `external/sfizz/external/invoke.hpp` | MIT |
| atomic_queue | `external/sfizz/external/atomic_queue` | MIT |
| jsl, fmidi | `external/sfizz/external/jsl`, `fmidi` | Boost 1.0 |
| ThreadPool | `external/sfizz/external/threadpool` | zlib |
| cephes (i0, chbevl) | `external/sfizz/external/cephes` | BSD (permission from the author) |
| st_audiofile | `external/sfizz/external/st_audiofile` | BSD 2-Clause |
| dr_libs (dr_wav, dr_flac, dr_mp3) | `.../st_audiofile/thirdparty/dr_libs` | MIT-0 / public domain |
| stb_vorbis | `.../st_audiofile/thirdparty/stb_vorbis` | MIT / public domain |
| libaiff | `.../st_audiofile/thirdparty/libaiff` | MIT |
| WavPack | `.../st_audiofile/thirdparty/wavpack` | BSD 3-Clause |
| pugixml | `external/sfizz/src/external/pugixml` | MIT |
| Tunings | `external/sfizz/src/external/tunings` | MIT |
| kiss_fft | `external/sfizz/src/external/kiss_fft` | BSD 3-Clause |
| cpuid | `external/sfizz/src/external/cpuid` | BSD 3-Clause |
| spline | `external/sfizz/src/external/spline` | BSD 3-Clause |
| hiir | `external/sfizz/src/external/hiir` | WTFPL |
| Faust RBJ filters | `external/sfizz/src/sfizz/dsp/filters/rbj_filters.dsp` | LGPL with the FAUST exception (the generated C++ that is compiled is free of it) |
| Freeverb (algorithm and tuning, by Jezar at Dreampoint), written anew for the reverb | `src/fx_chain.cpp` | public domain |
| [clap-wrapper](https://github.com/free-audio/clap-wrapper) | fetched by CMake | MIT |
| [IBM Plex Sans Condensed](https://github.com/IBM/plex) (from [google/fonts](https://github.com/google/fonts/tree/main/ofl/ibmplexsanscondensed)), built into the editor | `resources/fonts` | SIL Open Font License 1.1 (`resources/fonts/OFL.txt`) |
| [CLAP SDK](https://github.com/free-audio/clap) | fetched by clap-wrapper | MIT |
| [VST 3 SDK](https://github.com/steinbergmedia/vst3sdk) 3.8 | fetched by clap-wrapper | MIT |
| [Dear ImGui](https://github.com/ocornut/imgui) | fetched by CMake | MIT |
| [stb_image](https://github.com/nothings/stb) (Linux only) | fetched by CMake | public domain or MIT |
| [Signalsmith Stretch](https://github.com/Signalsmith-Audio/signalsmith-stretch) | fetched by CMake | MIT |
| [Signalsmith Linear](https://github.com/Signalsmith-Audio/linear) 0.6.6 | fetched by CMake | MIT |
| [samplecloud-cpp](https://github.com/agorka2000-droid/samplecloud-cpp) | fetched by CMake | MIT |
| [JSON for Modern C++](https://github.com/nlohmann/json) 3.11.3 | fetched by samplecloud-cpp | MIT |
| [libcurl](https://curl.se/libcurl/) (Linux only, system library) | linked by samplecloud-cpp | curl (MIT-style) |

VST is a registered trademark of Steinberg Media Technologies GmbH.
