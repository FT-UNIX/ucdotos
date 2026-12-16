// review probe for PR #82: runs revproc's "heir" scenario as pid 1
#include <unistd.h>
int main(void) { char *av[] = {"revproc", "heir", 0}; execve("/bin/revproc", av, environ); return 1; }
