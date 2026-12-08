// dl_iterate_phdr (<link.h>): how GCC's unwinder (libgcc_eh.a, the port
// libstdcxx) finds the unwind tables of the code a throw passes through.
// It reports one object, the program: its code as a PT_LOAD and its
// .eh_frame_hdr as PT_GNU_EH_FRAME, from the bounds Src/user/user.ld puts
// around them. Shared libraries are not reported yet: a throw through a
// library's code ends in std::terminate.
//
// The headers must stay where they are while the program runs: the
// unwinder keeps pointers into them between calls.
#include <link.h>

#include <cstddef>
#include <cstdint>

extern "C" const char __code_start[], __code_end[], __eh_frame_hdr_start[], __eh_frame_hdr_end[];

namespace qos::runtime::dl_iterate_phdr::detail {

Elf32_Phdr program_headers[2];

Elf32_Addr address_of(const char *place)
{
	return static_cast<Elf32_Addr>(reinterpret_cast<std::uintptr_t>(place));
}

} // namespace qos::runtime::dl_iterate_phdr::detail

extern "C" int dl_iterate_phdr(int (*const callback)(dl_phdr_info *, std::size_t, void *), void *const data)
{
	namespace detail = qos::runtime::dl_iterate_phdr::detail;
	auto &code = detail::program_headers[0];
	code.p_type = PT_LOAD;
	code.p_vaddr = detail::address_of(__code_start);
	code.p_memsz = detail::address_of(__code_end) - code.p_vaddr;
	auto &tables = detail::program_headers[1];
	tables.p_type = PT_GNU_EH_FRAME;
	tables.p_vaddr = detail::address_of(__eh_frame_hdr_start);
	tables.p_memsz = detail::address_of(__eh_frame_hdr_end) - tables.p_vaddr;
	dl_phdr_info program{.dlpi_addr = 0, .dlpi_name = "", .dlpi_phdr = detail::program_headers,
		.dlpi_phnum = 2, .dlpi_adds = 1, .dlpi_subs = 0};
	return callback(&program, sizeof program, data);
}
