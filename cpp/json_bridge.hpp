// Thin JSON/JSONL -> EDN bridge for jank apps (opt-in :data/json capability).
// Backed by ibireme/yyjson (ANSI C89, off Boehm GC, RAII unique_ptr cleanup).
// Never throws across the jank boundary; returns tagged EDN strings:
//   "[:ok <edn>]"  or  "[:err {:code :json-parse :msg \"...\"}]"
// JSON object keys are emitted as EDN strings (100% lossless for date keys,
// ISINs, dotted tickers, and arbitrary UTF-8 keys).
#pragma once

#include <string>

namespace json
{

std::string to_edn(std::string const &s);
std::string jsonl_to_edn(std::string const &s);

} // namespace json
