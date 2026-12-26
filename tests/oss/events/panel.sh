#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
set -eu
export TMPDIR=$PWD
{
cat <<'PRE'
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <assert.h>
#include <errno.h>
#include <ctype.h>
#include <stdbool.h>
typedef unsigned char u8;
struct device {const char *of_node;};
static const char *blob;
static int bytes;
static int of_chosen=1;
static bool uke=true;
#define of_machine_is_compatible(x) uke
#define of_device_is_compatible(n,c) (!strcmp(n,c))
#define of_get_property(n,k,b) (*(b)=get_bytes(),blob)
static int get_bytes(void){return bytes;}
static int hex2bin(u8 *dst,const char *p,size_t n)
{
 for(size_t i=0;i<n;i++){
   char part[3]={p[2*i],p[2*i+1],0};
   if(!isxdigit(part[0])||!isxdigit(part[1]))return -EINVAL;
   dst[i]=strtoul(part,NULL,16);
 }
 return 0;
}
PRE
sed -n '/^static const char \*o82_boot_value/,/^}/p;/^static int o82_boot_data/,/^}/p' "$linux"/drivers/gpu/drm/panel/panel-xiaomi-o82.c
cat <<'POST'
#define S36 "msm_drm.dsi_display0=qcom,mdss_dsi_o82_36_02_0a_dualdsi_dsc_vid"
#define S42 "msm_drm.dsi_display0=qcom,mdss_dsi_o82_42_02_0b_dualdsi_dsc_vid"
#define WP "msm_drm.oled_wp="
#define ID "msm_drm.build_id="
static int checks;
int main(void)
{
 struct device a={"xiaomi,o82-36-02-0a"},b={"xiaomi,o82-42-02-0b"},c={"other"};
 u8 data[3]={0};
#define TEST(d,txt,key,len,result) do{blob=(txt);bytes=sizeof(txt);assert(o82_boot_data(&(d),key,data,len)==(result));checks++;}while(0)
 TEST(a,S36 " " ID "aa",ID,1,0);assert(data[0]==0xaa);
 TEST(b,"\t " S42 ":dsi0 " WP "0X1234Ff \t ",WP,3,0);
 assert(data[0]==0x12 && data[1]==0x34 && data[2]==0xff);
 TEST(a,WP "c81279 " S36 ":\t" ID "0xAb",ID,1,0);assert(data[0]==0xab);
 TEST(a,WP "c81279 " S36 ":\t" ID "0xAb",WP,3,0);
 TEST(a,S42 " " ID "aa",ID,1,-ENODATA);
 TEST(c,S42 " " ID "aa",ID,1,-ENODATA);
 TEST(a,S36 " " ID "ab " ID "ab",ID,1,-ENODATA);
 TEST(a,S36 " " WP "005500 " WP "abcd12",WP,3,-ENODATA);
 TEST(a,S36 " " S36 " " ID "aa",ID,1,-ENODATA);
 TEST(a,S36 " " S42 " " ID "aa",ID,1,-ENODATA);
 TEST(a,S36 "x " ID "aa",ID,1,-ENODATA);
 TEST(a,"x" S36 " " ID "aa",ID,1,-ENODATA);
 TEST(a,S36 " x" ID "aa",ID,1,-ENODATA);
 TEST(a,S36 " " WP "abc",WP,3,-ENODATA);
 TEST(a,S36 " " WP "abcdef2",WP,3,-ENODATA);
 TEST(a,S36 " " ID "ff0",ID,1,-ENODATA);
 TEST(a,S36 " " ID "xx",ID,1,-ENODATA);
 TEST(a,S36 " " ID "",ID,1,-ENODATA);
 TEST(a,S36 " " WP "fffefg",WP,3,-ENODATA);
 TEST(a,S36 " msm_drm.sec_oled_wp=abcdef",WP,3,-ENODATA);
 TEST(a,S36 " " ID "aa\0 " ID "bb",ID,1,-ENODATA);
 TEST(a,S36 " " ID "aa\n",ID,1,-ENODATA);
 TEST(a," " ID "aa",ID,1,-ENODATA);
 TEST(a,"",ID,1,-ENODATA);
 TEST(a,S36,ID,1,-ENODATA);
 TEST(a,S36 " " ID "ab",ID,1,0);
 --bytes;assert(o82_boot_data(&a,ID,data,1)==-ENODATA);checks++;
 uke=false;TEST(a,S36 " " ID "ab",ID,1,-ENODATA);uke=true;
 of_chosen=0;TEST(a,S36 " " ID "ab",ID,1,-ENODATA);
 printf("Panel metadata parser: %d valid/rejection cases passed\n",checks);
 return 0;
}
POST
}>test-panel.c
gcc -g -Wall -Werror -O1 -fsanitize=address,undefined -fno-omit-frame-pointer test-panel.c -o test-panel.bin
./test-panel.bin
