# Test samples

The self-tests read the files in this folder (`Explorer2.exe --self-test all`). They are also
handy for trying out the viewers.

Most of the files were made for this project and are covered by the repository licence
(see [Made for this project](#made-for-this-project)). Eighteen come from other projects. They
are listed below with their authors and licences, and are byte-for-byte copies of the originals;
only some file names differ.

One of them, `quake2_ratamahatta.md2`, must not be distributed commercially. Read
[One file with a non-commercial restriction](#one-file-with-a-non-commercial-restriction) before
you sell copies of Explorer2 or put it into a commercial product.

## Files from other projects

| File | What it is | Taken from | Credit | Licence |
| --- | --- | --- | --- | --- |
| `blender_box.blend` | Blender 2.93 default scene | [assimp](https://github.com/assimp/assimp), `test/models/BLEND/box.blend` | assimp team | BSD 3-Clause, [text](LICENSES/assimp-LICENSE.txt) |
| `chinook_sample.sqlite` | Chinook sample database | [chinook-database](https://github.com/lerocha/chinook-database), `ChinookDatabase/DataSources/Chinook_Sqlite.sqlite` | © 2008-2024 Luis Rocha | MIT, [text](LICENSES/Chinook-LICENSE.md) |
| `collada_elf_girl.dae` | "Elf Girl" character model | [three.js](https://github.com/mrdoob/three.js) examples, `examples/models/collada/elf/elf.dae`; original on [Sketchfab](https://sketchfab.com/3d-models/elf-girl-52f2e84961b94760b7805c178890d644) | "Elf Girl" by [halloween](https://sketchfab.com/yellow09) | [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/) |
| `dxt1_gradient.dds` | DXT1 texture | [Pillow](https://github.com/python-pillow/Pillow), `Tests/images/dxt1-rgb-4bbp-noalpha_MipMaps-1.dds` | Metallicow | CC0 / public domain, as stated by the author in [Pillow pull request 1644](https://github.com/python-pillow/Pillow/pull/1644#issuecomment-169101551) |
| `eagle_board.brd`, `eagle_schematic.sch` | Adafruit Feather RP2040, Eagle board and schematic | [Adafruit-Feather-RP2040-PCB](https://github.com/adafruit/Adafruit-Feather-RP2040-PCB), `Adafruit Feather RP2040.brd` and `.sch` | Designed by Adafruit Industries | Creative Commons Attribution, Share-Alike; see the [upstream README](LICENSES/Adafruit-Feather-RP2040-PCB-README.md), which has to accompany the files |
| `hopper.xbm`, `hopper.xpm`, `hopper_color.ppm`, `hopper_lossless.qoi` | Pillow's "hopper" test image | [Pillow](https://github.com/python-pillow/Pillow), `Tests/images/hopper.xbm`, `.xpm`, `.ppm`, `.qoi` | Pillow contributors; the photograph of Grace Hopper is a U.S. Navy picture in the public domain | MIT-CMU, [text](LICENSES/Pillow-LICENSE.txt) |
| `truevision_abc.tga` | Targa image with an image-ID field | [Pillow](https://github.com/python-pillow/Pillow), `Tests/images/tga_id_field.tga` | Pillow contributors | MIT-CMU, [text](LICENSES/Pillow-LICENSE.txt) |
| `interf_u.kicad_pcb`, `interf_u.kicad_sch` | KiCad demo project "interf_u" | [KiCad](https://gitlab.com/kicad/code/kicad), `demos/interf_u/` | KiCad Developers | [CC BY-SA 4.0](https://creativecommons.org/licenses/by-sa/4.0/) |
| `khronos_box.glb` | glTF sample model "Box" | [glTF-Sample-Assets](https://github.com/KhronosGroup/glTF-Sample-Assets), `Models/Box/glTF-Binary/Box.glb` | © 2017 Cesium | [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/) |
| `minimal_document.pdf` | One-page PDF | [py-pdf/sample-files](https://github.com/py-pdf/sample-files), `001-trivial/minimal-document.pdf` | py-pdf sample-files contributors | [CC BY-SA 4.0](https://creativecommons.org/licenses/by-sa/4.0/) |
| `quake2_ratamahatta.md2` | "Ratamahatta" player model for Quake II | [three.js](https://github.com/mrdoob/three.js) examples, `examples/models/md2/ratamahatta/ratamahatta.md2` | Brian "EvilBastard" Collins, 1998 | **Non-commercial only, not covered by the GPL**; terms in the model's [readme](LICENSES/Ratamahatta-readme.txt) |
| `sample_2layers.psd` | Photoshop file with two layers | [psd-tools](https://github.com/psd-tools/psd-tools), `tests/psd_files/2layers.psd` | psd-tools contributors, © 2019 Kota Yamaguchi | MIT, [text](LICENSES/psd-tools-LICENSE.txt) |
| `sample_deck.pptx` | PowerPoint file with one slide | [python-pptx](https://github.com/scanny/python-pptx), `tests/test_files/test.pptx` | © 2013 Steve Canny | MIT, [text](LICENSES/python-pptx-LICENSE.txt) |

The licence texts that have to travel with these files are in [`LICENSES/`](LICENSES). These
licences apply to the listed files only, not to Explorer2.

## One file with a non-commercial restriction

`quake2_ratamahatta.md2` is the "Ratamahatta" player model for Quake II, made by Brian
"EvilBastard" Collins in 1998. Its [readme](LICENSES/Ratamahatta-readme.txt) allows anyone to
edit the model as long as the author is credited, and says that the model is not to be
distributed as part of any commercial product. The readme also names an earlier model,
"Forgotten One", as its base. QUAKE and QUAKE II are registered trademarks of id Software, Inc.

That restriction is stricter than the GPL, so this one file is **not** covered by the
repository licence. It is included because Explorer2 is given away free of charge.

If you sell copies of Explorer2, or ship it inside a commercial product, delete
`quake2_ratamahatta.md2` and its readme first. Nothing depends on the file: the self-test that
reads it is skipped when it is absent, and `quake2_sphere.md2` exercises the same reader.

## Made for this project

Every other file in this folder was written or generated for Explorer2 and contains nothing
taken from elsewhere. Some of them cite real books and papers, or use well-known reference
values such as a few rows of the Iris data set; the files themselves are original.

[`tools/make_samples.py`](../tools/make_samples.py) regenerates the following ones from the
formulas and text it contains:

`icosahedron_model.3ds`, `quake2_sphere.md2`, `torus_ascii.stl`, `wavefront_torus.obj`,
`torus_mesh.vtk`, `octahedron_mesh.ply`, `geomview_pyramid.off`, `box_part.3mf`,
`bracket_cad.dxf`, `vector_illustration.svg`, `sample.bdf`, `sample_book.epub`,
`shapes_presentation.odp`, `word_document.docx`, `calc_spreadsheet.ods`, `parcels_gis.dbf`,
`bootloader_image.srec`.

Domain-organized sample files live in semantic subdirectories matching `src/formats/`
(`3d/`, `cad/`, `images/`, `raw/`, `eda/`, `waveforms/`, `archives/`, `docs/`, `data/`,
`gis/`, `audio/`, `security/`) and are regenerated deterministically by:

- [`tools/generate_samples_3d_cad.py`](../tools/generate_samples_3d_cad.py)
- [`tools/generate_samples_images.py`](../tools/generate_samples_images.py)
- [`tools/generate_samples_eda_waveforms.py`](../tools/generate_samples_eda_waveforms.py)
- [`tools/generate_samples_archives.py`](../tools/generate_samples_archives.py)
- [`tools/generate_samples_docs_data.py`](../tools/generate_samples_docs_data.py)
- [`tools/generate_samples_captions_audio.py`](../tools/generate_samples_captions_audio.py)

`archives/arj32_made_by_arj.arj` was packed with the ARJ32 3.10 program from text written for the
test, so it shows what a genuine ARJ header looks like. `archives/deflate64_made_by_7zip.zip` and
`.7z` and `archives/ppmd_made_by_7zip.zip` and `.7z` were packed with 7-Zip, as nothing in Python
writes Deflate64 or PPMd. So was `archives/processor_filters_made_by_7zip.7z`, one filter per file;
`archives/xz_processor_filters.xz` holds eight streams packed by liblzma 5.8.2, one filter each, and
`archives/zstd_packed_weights.zst` was packed by libzstd. `archives/rar?_*_made_by_winrar.rar` were packed with WinRAR 6.02 from
files generated for the test. `archives/rar20_solid.rar` comes from a packer written for the test,
as no current program writes RAR 2.0; WinRAR unpacks it to the same files. `archives/rar4_parts.*` and
`archives/rar5_parts.*` are one archive each in three parts, made by WinRAR 6.02 from generated texts.
`archives/ace_modes.ace` and `archives/ace_parts.*` come from a packer written for the test after the
sources of `acefile`, as WinACE is no longer sold; no file packed by WinACE itself was at hand.
`archives/lha_rare_methods.lzh` comes from [`tools/generate_samples_lha.py`](../tools/generate_samples_lha.py);
WinRAR unpacks its `-lh2-` file to the same bytes, but knows none of the other three methods.

`archives/release_notes.txt.lzma`, `archives/source_tree.tlz`, `archives/release_notes.txt.lz` (two members) and
`archives/source_tree.tar.lz` hold LZMA streams packed by liblzma (through Python) from texts written for the test; the
lzip header and trailer around them are written by the script. `audio/lossless_album_track.ape`,
`audio/sacd_stereo_dsd64.dsf`, `audio/field_recording.tta`, `audio/voice_memo.amr` and `audio/wideband_call.awb` have
correct headers, frame tables and tags around placeholder bytes instead of sound: the readers list what such a file
says about itself and do not decode it.

`data/hdf5_indexes_and_packings.h5`, `data/hdf5_oldest_layout.h5`, `data/hdf5_shared_messages.h5` and
`data/hdf5_types_and_attributes.h5` were written by the HDF5 library 1.14.4 from generated numbers and texts.

`data/arrow_every_type.arrow` was written by polars 1.43.2 from generated values, `data/arrow_rare_types.arrows` and
`data/arrow_big_endian.arrows` by a script after Arrow's format description, with the types polars does not write.

`data/r_table.rds`, `data/r_workspace_text.RData` and `data/r_objects.rda` were written by a script after the sources of
R (`serialize.c`), not by R.

`3d/vtk_*` were written by a script after the format's description, not by the Visualization Toolkit itself: solids and a
ball whose volumes are known.

`images/webp_*_made_by_libwebp.webp` were encoded with libwebp 1.2.1 from a picture drawn for the
test; the checksums in the tests come from libwebp's own decoder.

`images/*_made_by_libtiff.tif` were packed by libtiff 4.7.1 (through Pillow) from pictures drawn for the test: fax
Group 4 with the bits of each byte reversed, Group 3 with two-dimensional rows at 204 x 98 dots an inch, plain runs, and
a drawing wider than 16,384 dots, and three pages packed in three ways. The checksums in the tests come from libtiff's own
decoder. `images/cals_drawing_turned.cal` holds a fax Group 4 picture packed by libtiff under a CALS header written by a script.
`eda/autocad_drawing_sheet.dxf` was written by a script: lines, line types, text, hatches, dimensions and blocks.
`eda/altium_sheet_colours.schdoc` and `eda/altium_binary_pins.schlib` were written by a script from public descriptions of
the format, not by Altium Designer: a sheet with every kind of record, and a library with pins in the binary form.
`cad/autocad_solids_walls_blocks.dxf` too: walls, meshes, nested blocks and the two ACIS samples as solids.
`images/coreldraw*_shapes.cdr` were written by a script from the description of the format in libcdr, not by CorelDRAW.

`docs/djvu_*_made_by_djvulibre.djvu` were put together with the tools of DjVuLibre 3.5.27 from
pictures and texts made for the test; the checksums are of the pages as its `ddjvu` shows them.
`docs/djvu_fax_letters.djvu` holds fax Group 4 strips packed by libtiff; the checksums are of the drawn picture.

`3d/smoke_plume.vdb` is a frame of a small smoke simulation, written by Blender 2.79 with OpenVDB 3.1.
`3d/level_sets_stream.vdb` was written by a script that follows the OpenVDB sources.

## Adding a sample

Add a file here only if you made it yourself or its licence clearly allows redistribution, and
record where it came from in the table above.
