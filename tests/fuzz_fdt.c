/* Host fuzz test for kernel/fdt.c (Linux). From the project root:
 *   qemu-system-aarch64 -M virt,dumpdtb=/tmp/v.dtb -cpu cortex-a76 -m 512M -kernel kernel/kernel.elf -append test=all -display none
 *   gcc -O1 -g -w -fsanitize=address,undefined -fno-sanitize-recover=all -include string.h -Ikernel tests/fuzz_fdt.c kernel/fdt.c -o /tmp/fuzz
 *   /tmp/fuzz /tmp/v.dtb
 */
#include <stdio.h>
#include <stdlib.h>
#include "kernel.h"
bool streq(const char*a,const char*b){while(*a&&*a==*b){a++;b++;}return *a==*b;}
int main(int c,char**v){(void)c;FILE*f=fopen(v[1],"rb");static uint8_t o[2<<20];size_t n=fread(o,1,sizeof o,f);
 uint32_t tot=o[4]<<24|o[5]<<16|o[6]<<8|o[7];struct boot_info i;if(!fdt_read((uintptr_t)o,&i)||i.ram_size!=512ul<<20||!streq(i.bootargs,"test=all"))return printf("base fail\n"),1;
 uint32_t so=o[8]<<24|o[9]<<16|o[10]<<8|o[11];srand(1);int ok=0;(void)n;
 for(int k=0;k<300000;k++){uint8_t*m=malloc(tot);__builtin_memcpy(m,o,tot);int e=1+rand()%6;while(e--){uint32_t p=rand()%4==0?8+rand()%32:so+rand()%(rand()%2?600:9000);if(p<tot)m[p]=rand()%3?rand():(rand()%2?0xff:0);}
  ok+=fdt_read((uintptr_t)m,&i);free(m);}
 printf("fuzz: 300000 corrupted trees, %d still accepted, no memory errors\n",ok);}
