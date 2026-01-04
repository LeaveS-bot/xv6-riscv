#pragma once
#include "types.h"
#include "stat.h"
#include "vfs.h"

struct fat_bpb {
  uchar  jmp[3];
  uchar  oem[8];
  ushort bytes_per_sector;
  uchar  sectors_per_cluster;
  ushort reserved;
  uchar  fats;
  ushort root_entries;
  ushort total16;
  uchar  media;
  ushort fat_size16;
  ushort sectors_per_track;
  ushort heads;
  uint   hidden;
  uint   total32;
  uint   fat_size32;
  ushort flags;
  ushort version;
  uint   root_cluster;
  ushort fsinfo;
  ushort bk_boot;
  uchar  reserved2[12];
  uchar  drive;
  uchar  nt_flags;
  uchar  sig;
  uint   volume_id;
  uchar  label[11];
  uchar  type_label[8];
} __attribute__((packed));

struct fat_fsinfo {
  uint lead_sig;
  uchar reserved1[480];
  uint struc_sig;
  uint free_count;
  uint next_free;
  uchar reserved2[12];
  uint trail_sig;
} __attribute__((packed));

struct fat_dirent {
  uchar name[11];
  uchar attr;
  uchar ntres;
  uchar crt_time_tenth;
  ushort crt_time;
  ushort crt_date;
  ushort lst_acc_date;
  ushort fst_clus_hi;
  ushort wrt_time;
  ushort wrt_date;
  ushort fst_clus_lo;
  uint   file_size;
} __attribute__((packed));

// 仅短文件名 + 只读
int fat32_mount(int dev, struct vnode **root_out);
uint fat32_root_cluster(void);
