#pragma once

#ifdef __cplusplus
extern "C" {
#endif

// vine_ext4_extract's counterpart for EROFS, the file system newer
// Android images use. Same output, arguments and result.
int vine_erofs_extract(const char *image, const char *dest, const char *owners_path,
                       char *err, unsigned long err_len);

// Either of them, by what the image holds
int vine_image_extract(const char *image, const char *dest, const char *owners_path,
                       char *err, unsigned long err_len);

#ifdef __cplusplus
}
#endif
