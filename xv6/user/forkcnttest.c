// getforkcount(): successful forks by the caller, and nothing else.
#include "kernel/types.h"
#include "user/user.h"

// More than half of the 128 MB machine: a copy of this process cannot fit.
#define HOG (80 * 1024 * 1024)

static void
fail(char *what, int got, int want)
{
  printf("forkcnttest: FAIL %s: got %d, want %d\n", what, got, want);
  exit(1);
}

static void
check(char *what, int got, int want)
{
  if(got != want)
    fail(what, got, want);
}

// fork a child that exits at once; 0 on success.
static int
spawn(void)
{
  int pid = fork();
  if(pid == 0)
    exit(0);
  return pid < 0 ? -1 : 0;
}

static void
reap(int n)
{
  int status;
  while(n-- > 0){
    check("wait", wait(&status) > 0, 1);
    check("child status", status, 0);
  }
}

// Three successes and one failure of the memory copy must count three.
static void
copy_failure(void)
{
  int i, before = getforkcount();

  for(i = 0; i < 3; i++)
    check("fork", spawn(), 0);
  reap(3);
  check("after three forks", getforkcount() - before, 3);

  if(sbrk(HOG) == (char *)-1)
    fail("sbrk", -1, 0);
  check("fork without memory", spawn(), -1);
  check("after the failed copy", getforkcount() - before, 3);
  sbrk(-HOG);
  printf("forkcnttest: 3 forks and 1 forced failure report %d\n", getforkcount() - before);
}

// A new process starts at zero, and its forks are its own.
static void
own_count(void)
{
  int before = getforkcount();
  int pid = fork();

  if(pid == 0){
    check("new process", getforkcount(), 0);
    check("grandchild fork", spawn(), 0);
    reap(1);
    check("child count", getforkcount(), 1);
    exit(0);
  }
  check("fork", pid > 0, 1);
  reap(1);
  check("child's forks are not ours", getforkcount() - before, 1);

  // The next process takes the slot just freed by one that had forked: it must not inherit.
  if(fork() == 0){
    check("reused slot", getforkcount(), 0);
    exit(0);
  }
  reap(1);
}

// The other failure: no free slot in the process table.
static void
table_full(void)
{
  int before = getforkcount();
  int made = 0, fds[2];
  char c;

  check("pipe", pipe(fds), 0);
  for(;;){
    int pid = fork();
    if(pid < 0)
      break;
    if(pid == 0){
      close(fds[1]);
      read(fds[0], &c, 1); // hold the slot until the parent is done
      exit(0);
    }
    made++;
  }
  check("table filled", made > 0, 1);
  check("after the table filled", getforkcount() - before, made);
  close(fds[0]);
  close(fds[1]);
  reap(made);
  check("slots reused", spawn(), 0);
  reap(1);
  check("after reuse", getforkcount() - before, made + 1);
}

int
main(void)
{
  check("fresh process", getforkcount(), 0);
  copy_failure();
  own_count();
  table_full();
  printf("forkcnttest: OK\n");
  exit(0);
}
