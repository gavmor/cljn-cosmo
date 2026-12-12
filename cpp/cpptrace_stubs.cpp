// Stubs for the cpptrace subset build (see build-sysroot.sh).
// binary/object.cpp needs dladdr/Dl_info, which Cosmopolitan's dlfcn.h
// does not declare, and jit/jit_objects.cpp needs the ELF/Mach-O
// parsers. With symbols=NOTHING, object info is empty by design:
// raw addresses resolve to null frames.
#include <cpptrace/basic.hpp>

#include <vector>

namespace cpptrace {
inline namespace v1 {
namespace detail {

object_frame get_frame_object_info(frame_ptr address) {
  return object_frame{address, 0, ""};
}

std::vector<object_frame> get_frames_object_info(
    const std::vector<frame_ptr>& addresses) {
  std::vector<object_frame> frames;
  frames.reserve(addresses.size());
  for (frame_ptr address : addresses) {
    frames.push_back(get_frame_object_info(address));
  }
  return frames;
}

object_frame resolve_safe_object_frame(const safe_object_frame& frame) {
  return object_frame{frame.raw_address,
                      frame.address_relative_to_object_start,
                      frame.object_path};
}

void register_jit_object(const char*, std::size_t) {}
void unregister_jit_object(const char*) {}
void clear_all_jit_objects() {}

} // namespace detail
} // namespace v1
} // namespace cpptrace
