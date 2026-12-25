#ifndef PJD_UARCH_LOADER_H
#define PJD_UARCH_LOADER_H

#include "renderer/raster_types.h"

typedef struct Archive* ArchiveHandle;

ArchiveHandle OpenArchive(const char* filename);
void CloseArchive(ArchiveHandle handle);
void DumpExportTable(ArchiveHandle archive, const char* className);
const struct ExportEntry* FindExportByName(ArchiveHandle archive, const char* name, const char* className);

// class loaders
MeshHandle LoadMeshFromArchive(ArchiveHandle archive, const char* name, AllocationType allocType);

#endif // PJD_UARCH_LOADER_H