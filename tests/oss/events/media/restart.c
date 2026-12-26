// SPDX-License-Identifier: GPL-2.0-only
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include "include/uapi/misc/fastrpc.h"
typedef uint32_t u32;
struct fastrpc_invoke_ctx {
	u32 pid, handle, sc, nscalars;
	int refcount,node;
	struct fastrpc_invoke_args *args;
};
struct fastrpc_user {int lock,pending; bool uke_observe; struct fastrpc_invoke_ctx *interrupted;};
static struct fastrpc_invoke_ctx *current;
#define ERR_PTR(n) ((void *)(intptr_t)(n))
#define list_for_each_entry(i,l,n) for ((i)=*(l); (i)!=NULL; (i)=NULL)
#define list_move_tail(i,l) (*(l) = *(i))
static void spin_lock(int *l){ assert(!*l); *l=1; }
static void spin_unlock(int *l){ assert(*l); *l=0; }
static int kref_get_unless_zero(int *p) { if (*p) return ++*p; return 0; }
static void fastrpc_context_put(struct fastrpc_invoke_ctx *c){ assert(c->refcount>=2); --c->refcount; }
#include "restart.inc"
int main(void) {
	struct fastrpc_invoke_args a[2]={{0}},b[2]={{0}};
	struct fastrpc_invoke_ctx c={11,42,2,2,1,9,a}, who={.pid=11};
	struct fastrpc_user f={0,0,true,&c};
	current=&who;
	for(unsigned i=0;i<sizeof(b);i++) {
		((char *)b)[i]=1;
		assert(fastrpc_context_restore_interrupted(&f,42,2,b)==ERR_PTR(-EBUSY));
		assert(!f.lock && !f.pending && c.refcount==1);
		((char *)b)[i]=0;
	}
	assert(!fastrpc_context_restore_interrupted(&f,41,2,b));
	assert(!fastrpc_context_restore_interrupted(&f,42,1,b));
	who.pid=12;
	assert(!fastrpc_context_restore_interrupted(&f,42,2,b));
	who.pid=11;
	assert(!f.pending && !f.lock);
	assert(fastrpc_context_restore_interrupted(&f,42,2,b)==&c);
	assert(!f.lock && f.pending==9 && c.refcount==1);
	b[0].fd=2;
	f.uke_observe=false;
	assert(fastrpc_context_restore_interrupted(&f,42,2,b)==&c);
	f.uke_observe=true;
	c.nscalars=0;
	assert(fastrpc_context_restore_interrupted(&f,42,2,NULL)==&c);
	puts("48 descriptor mutations and 6 restart controls passed");
}
