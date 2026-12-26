#pragma once

// Version of the gamehq.db layout, kept below storage/ and config/ so the
// library and the portable-profile importer cannot disagree about it. Raising
// it also means checking what the importer rewrites:
// docs/portable-import-inventory.md.
namespace database_schema
{
inline constexpr int kCurrentVersion = 9;
}
