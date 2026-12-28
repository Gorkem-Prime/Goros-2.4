#ifndef GOROS_ZIP_EXTRACT_H
#define GOROS_ZIP_EXTRACT_H

#include "types.h"

/* Dosya adinin .zip uzantili olup olmadigini kontrol eder (buyuk/kucuk harf duyarsiz). */
int zip_is_archive_name(const char* name);

/* Verilen ZIP arsivini dest_dir klasorune ayiklar.
 * Basarili olursa 0 doner; out_files ve out_dirs (NULL degilse) ayiklanan sayilari alir.
 * Hata durumunda negatif deger doner.
 */
int zip_extract_to_dir(const char* zip_path, const char* dest_dir,
                       int* out_files, int* out_dirs);

#endif /* GOROS_ZIP_EXTRACT_H */
