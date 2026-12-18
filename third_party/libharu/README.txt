libHaru 2.4.6 (https://github.com/libharu/libharu, the zlib licence), as it is published, without what is not used here: the
fonts and encodings for Chinese, Japanese and Korean, PNG through libpng (src/documents/Picture.cpp reads those) and the demos.
include/zlib.h and include/hpdf_config.h are Strata's: they have it use miniz in place of zlib.
