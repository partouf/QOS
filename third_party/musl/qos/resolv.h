/* What the resolver uses of musl's <resolv.h> */
#ifndef MUSL_QOS_RESOLV_H
#define MUSL_QOS_RESOLV_H

int __res_mkquery(int, const char *, int, int, const unsigned char *, int, const unsigned char *, unsigned char *, int);
int __dn_expand(const unsigned char *, const unsigned char *, const unsigned char *, char *, int);

#endif
