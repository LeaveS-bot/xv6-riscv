// 史方荣改的：防止重复定义 stat 结构
#ifndef STAT_H
#define STAT_H

#define T_DIR     1   // Directory
#define T_FILE    2   // File
#define T_DEVICE  3   // Device

struct stat {
  int dev;     // File system's disk device
  uint ino;    // Inode number
  short type;  // Type of file
  short nlink; // Number of links to file
  short major; // Major device number (T_DEVICE only) //史方荣改的
  short minor; // Minor device number (T_DEVICE only) //史方荣改的
  uint64 size; // Size of file in bytes
};

#endif // STAT_H
