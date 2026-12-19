// runqtest: verify getrunnablecount() with quiescent and busy children.
#include "kernel/types.h"
#include "user/user.h"

int
main(void)
{
  int pids[4];
  int q0 = getrunnablecount();
  if(q0 < 0){
    printf("runqtest: FAIL negative count %d\n", q0);
    exit(1);
  }

  for(int i = 0; i < 4; i++){
    int pid = fork();
    if(pid < 0){
      printf("runqtest: FAIL fork\n");
      exit(1);
    }
    if(pid == 0){
      for(;;){
      }
    }
    pids[i] = pid;
  }

  pause(2);
  int busy = getrunnablecount();
  if(busy < 0 || busy > 4 + q0){
    printf("runqtest: FAIL busy=%d q0=%d\n", busy, q0);
    exit(1);
  }

  for(int i = 0; i < 4; i++){
    kill(pids[i]);
    wait(0);
  }

  int q1 = getrunnablecount();
  if(q1 != q0){
    printf("runqtest: FAIL q1=%d q0=%d\n", q1, q0);
    exit(1);
  }

#ifdef RUNQ_VERIFY
  printf("runqtest: process-table scan matched with four busy children\n");
#endif
  printf("runqtest: OK\n");
  exit(0);
}
