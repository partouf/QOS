/* The host test of musl's resolver (dns_test.cpp): its network and
 * resolv.conf replaced. Every query is answered with the test's answer. */
#include "lookup.h"

#include <string.h>

unsigned char dns_test_answer[4800];
int dns_test_answer_length;	/* < 0: no answer (as after a timeout) */
int dns_test_queries;		/* queries sent */
unsigned char dns_test_query[512];
int dns_test_query_length;

int __res_msend_rc(int nqueries, const unsigned char *const *queries, const int *qlens, unsigned char *const *answers,
	int *alens, int asize, const struct resolvconf *conf)
{
	(void)conf;
	for (int i = 0; i < nqueries; i++) {
		dns_test_queries++;
		dns_test_query_length = qlens[i] < (int)sizeof dns_test_query ? qlens[i] : (int)sizeof dns_test_query;
		memcpy(dns_test_query, queries[i], dns_test_query_length);
		if (dns_test_answer_length < 0) {
			alens[i] = 0;
			continue;
		}
		alens[i] = dns_test_answer_length < asize ? dns_test_answer_length : asize;
		memcpy(answers[i], dns_test_answer, alens[i]);
	}
	return 0;
}

int __get_resolv_conf(struct resolvconf *conf, char *search, size_t search_sz)
{
	(void)search_sz;
	memset(conf, 0, sizeof *conf);
	conf->ndots = 1;
	conf->timeout = 5;
	conf->attempts = 2;
	conf->nns = 1;
	if (search) *search = 0;
	return 0;
}
