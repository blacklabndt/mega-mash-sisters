// SPDX-License-Identifier: GPL-3.0-or-later
// What AMD's FidelityFX SDK 1.1.4 expects of a Windows compiler, for the PS5. Included before each of its files.
#pragma once
#include <locale>
#include <cwchar>
#include <cstring>
#include <cstdio>
#include <cerrno>
template<typename C> static int amd_copy(C* dst, size_t cap, const C* src) {
 if(!dst || !cap) return EINVAL;
 if(!src){dst[0]=0;return EINVAL;}
 size_t i=0;while(i<cap && src[i]) ++i;
 if(i==cap){dst[0]=0;return ERANGE;}
 std::memmove(dst,src,(i+1)*sizeof(C));return 0;
}
inline int wcscpy_s(wchar_t* a,size_t n,const wchar_t* s){return amd_copy(a,n,s);}
inline int strcpy_s(char* a,size_t n,const char* s){return amd_copy(a,n,s);}
template<size_t N> int wcscpy_s(wchar_t (&a)[N],const wchar_t* s){return amd_copy(a,N,s);}
template<size_t N> int strcpy_s(char (&a)[N],const char* s){return amd_copy(a,N,s);}
template<typename... A> int sprintf_s(char* a,size_t n,const char* fmt,A... args){
 if(!a||!n||!fmt)return -1;
 int r=std::snprintf(a,n,fmt,args...);
 if(r<0||size_t(r)>=n){a[0]=0;return -1;}return r;
}

static inline int amd_compare(const wchar_t* a,const wchar_t* b) {
 while(*a && *a==*b){++a;++b;}
 return (*a>*b)-(*a<*b);
}
#define wcscmp amd_compare
