// See LICENSE for license details.
// M-Bitmap baseline: 1-bit hardware physical-page bitmap + M-mode MPA/A world bit.

#include "mmu.h"

void mmu_t::nacc_check_root(const mem_access_info_t& access_info)
{
  const auto mode = access_info.effective_priv;
  const auto addr = access_info.transformed_vaddr;
  const auto type = access_info.type;
  const auto virt = access_info.effective_virt;
  if (proc->state.nacc_bitmap_fatal && mode != PRV_M)
    throw_access_exception(virt, addr, type);
}

bool mmu_t::nacc_bitmap_configured() const
{
  return proc && proc->state.bitmap_target_end &&
         proc->state.bitmap_target_end->read() > proc->state.bitmap_target_start->read();
}

bool mmu_t::nacc_effective_a(const mem_access_info_t& access_info) const
{
  if (access_info.type != FETCH && proc->state.prv == PRV_M &&
      get_field(proc->state.mstatus->read(), MSTATUS_MPRV) &&
      access_info.effective_priv != PRV_M)
    return get_field(proc->state.asstatus->read(), NACC_ASSTATUS_MPA);
  return proc->state.nacc_a;
}

uint8_t mmu_t::nacc_bitmap_tag(reg_t paddr, const mem_access_info_t& access_info, bool paged)
{
  (void)paged;
  if (proc->state.nacc_bitmap_fatal)
    throw_access_exception(access_info.effective_virt, access_info.transformed_vaddr, access_info.type);

  const reg_t start = proc->state.bitmap_target_start->read();
  const reg_t end = proc->state.bitmap_target_end->read();
  const reg_t storage = proc->state.bitmap_storage_base->read();
  if ((start & (PGSIZE - 1)) || (end & (PGSIZE - 1)) || end <= start)
    throw_access_exception(access_info.effective_virt, access_info.transformed_vaddr, access_info.type);
  if (paddr < start || paddr >= end)
    return 0;

  const reg_t page_index = (paddr - start) >> PGSHIFT;
  const reg_t page_count = (end - start) >> PGSHIFT;
  const reg_t bitmap_bytes = (page_count + 7) >> 3;
  const reg_t bitmap_addr = storage + (page_index >> 3);
  const reg_t bitmap_end = storage + bitmap_bytes;
  const unsigned paddr_bits = proc->paddr_bits();
  const auto fits_paddr = [paddr_bits](reg_t value) {
    return paddr_bits >= sizeof(reg_t) * 8 || (value >> paddr_bits) == 0;
  };
  if (page_count > ~reg_t(0) - 7 || bitmap_end < storage || bitmap_addr < storage ||
      bitmap_addr >= bitmap_end || !fits_paddr(start) ||
      (paddr_bits < sizeof(reg_t) * 8 && end > (reg_t(1) << paddr_bits)) ||
      !fits_paddr(storage) || !fits_paddr(bitmap_addr) ||
      (paddr_bits < sizeof(reg_t) * 8 && bitmap_end > (reg_t(1) << paddr_bits))) {
    nacc_poison(access_info);
  }
  if (!pmp_ok(bitmap_addr, 1, LOAD, PRV_M, false)) {
    nacc_poison(access_info);
  }
  nacc_trace("bitmap", "metadata", access_info.vaddr, paddr, access_info.type);
  uint8_t byte = 0;
  void* host_addr = sim->addr_to_mem(bitmap_addr);
  if (host_addr)
    memcpy(&byte, host_addr, 1);
  else if (!mmio_load(bitmap_addr, 1, &byte)) {
    nacc_poison(access_info);
  }
  return (byte >> (page_index & 7)) & 1;
}

bool mmu_t::nacc_io_grant_allows(reg_t addr, reg_t len, access_type type,
                               reg_t priv, bool agent_mode) const
{
  (void)addr; (void)len; (void)type; (void)priv; (void)agent_mode;
  return false;
}

uint8_t mmu_t::nacc_check_access(const mem_access_info_t& access_info, reg_t paddr, reg_t len, const uint8_t* cached_tag)
{
  const reg_t mode = access_info.effective_priv;
  const bool effective_a = nacc_effective_a(access_info);
  const reg_t access_end = paddr + len;
  if (access_end < paddr)
    throw_access_exception(access_info.effective_virt, access_info.transformed_vaddr, access_info.type);

  if (!nacc_bitmap_configured())
    return 0;

  const reg_t target_start = proc->state.bitmap_target_start->read();
  const reg_t target_end = proc->state.bitmap_target_end->read();
  const reg_t page_count = (target_end - target_start) >> PGSHIFT;
  const reg_t bitmap_bytes = (page_count + 7) >> 3;
  const reg_t storage_start = proc->state.bitmap_storage_base->read();
  const reg_t storage_end = storage_start + bitmap_bytes;
  if (storage_end < storage_start)
    throw_access_exception(access_info.effective_virt, access_info.transformed_vaddr, access_info.type);
  // Bitmap backing storage is M-mode data-only.
  if (paddr < storage_end && access_end > storage_start &&
      (access_info.type == FETCH || mode != PRV_M))
    throw_access_exception(access_info.effective_virt, access_info.transformed_vaddr, access_info.type);

  if (mode == PRV_M)
    return 0;

  if (proc->state.nacc_bitmap_fatal)
    throw_access_exception(access_info.effective_virt, access_info.transformed_vaddr, access_info.type);

  const uint8_t tag = cached_tag ? *cached_tag : nacc_bitmap_tag(paddr, access_info, true);
  const bool allowed = (tag == 0) || effective_a;
  if (!allowed)
    throw_access_exception(access_info.effective_virt, access_info.transformed_vaddr, access_info.type);
  return tag;
}

[[noreturn]] void mmu_t::nacc_poison(const mem_access_info_t& info)
{
  proc->state.nacc_bitmap_fatal = true;
  flush_tlb("fatal");
  throw_access_exception(info.effective_virt, info.transformed_vaddr, info.type);
  abort();
}

uint8_t mmu_t::nacc_root_tag(reg_t paddr, const mem_access_info_t& info)
{
  (void)paddr; (void)info;
  return 0;
}

bool mmu_t::nacc_guarded_page(reg_t paddr) const
{
  if (!proc || !nacc_bitmap_configured()) return false;
  const auto page = paddr & ~reg_t(PGSIZE - 1);
  const auto start = proc->state.bitmap_storage_base->read();
  const auto bytes = (((proc->state.bitmap_target_end->read() -
                        proc->state.bitmap_target_start->read()) >> PGSHIFT) + 7) >> 3;
  return start + bytes < start || (page >= start && page < start + bytes);
}

void mmu_t::nacc_check_hit_slow(const tlb_entry_t& entry, reg_t addr, reg_t len,
                               access_type type, const mem_access_info_t* original)
{
  auto info = original ? *original : generate_access_info(addr, type, {});
  nacc_check_root(info);
  nacc_check_access(info, entry.target_addr + addr % PGSIZE, len, &entry.nacc_raw_tag);
}

#ifdef NACC_MMU_TRACE
void mmu_t::nacc_trace(const char* event, const char* reason, reg_t va, reg_t pa,
                       access_type type, uint8_t tag)
{
  if (!proc) return;
  fprintf(stderr, "NACC_MMU %s %s va=%lx pa=%lx type=%u tag=%u prv=%u a=%u epoch=%lu\n",
          event, reason, va, pa, unsigned(type), unsigned(tag),
          proc ? unsigned(proc->state.prv) : 3, proc ? unsigned(proc->state.nacc_a) : 0,
          nacc_trace_epoch);
  if (!strcmp(event, "flush")) ++nacc_trace_epoch;
}
#endif
