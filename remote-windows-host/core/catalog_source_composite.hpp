#ifndef RWH_CORE_CATALOG_SOURCE_COMPOSITE_HPP
#define RWH_CORE_CATALOG_SOURCE_COMPOSITE_HPP

// HI-BOX-CATALOG-PACKAGED-APPS (#9): merges N catalog sources into one
// (FR-01). Portable (no platform headers) so the merge + dedup is
// unit-testable on any host.
//
// Production wires StartMenuSource (.lnk) + PackagedAppSource (AppX);
// Issue #9: packaged apps were structurally absent because the catalog
// had a single .lnk-only source. The composite keeps the .lnk source and
// adds the packaged source, deduping by identity_key via
// core::dedupeCatalog (packaged priority 20 beats start_menu priority 10,
// so an app present in BOTH sources appears ONCE, typed by its winning
// source). Source order is fixed by the constructor -> deterministic
// app_id derivation + dedup outcome.

#include <vector>

#include "core/catalog.hpp"          // dedupeCatalog, CatalogRecord
#include "core/catalog_service.hpp"  // CatalogSource

namespace remotewindows::core {

class CompositeCatalogSource : public CatalogSource {
 public:
  explicit CompositeCatalogSource(std::vector<CatalogSource*> sources)
      : sources_(std::move(sources)) {}

  std::vector<CatalogRecord> scan() override {
    // Merge every source (null entries skipped), then dedupe by
    // identity_key via core::dedupeCatalog: an app present in BOTH the
    // .lnk and packaged sources appears ONCE, typed by its winning
    // source (packaged priority 20 beats start_menu priority 10).
    // Order-preserving, so app_id derivation stays deterministic.
    std::vector<CatalogRecord> all;
    for (CatalogSource* s : sources_) {
      if (!s) continue;
      const std::vector<CatalogRecord> recs = s->scan();
      all.insert(all.end(), recs.begin(), recs.end());
    }
    return dedupeCatalog(std::move(all));
  }

 private:
  std::vector<CatalogSource*> sources_;
};

}  // namespace remotewindows::core

#endif  // RWH_CORE_CATALOG_SOURCE_COMPOSITE_HPP