#include "nbs_writer.h"
int main() {
    NbsWriter nbs;
    nbs.set_ticks_per_second(20);
    nbs.set_title("Test");
    nbs.set_author("Auth");
    nbs.add_layer("L1", 100, 100);
    nbs.add_note(0, 0, 0, 45);
    nbs.add_note(2, 0, 0, 48);
    nbs.write("minimal.nbs");
    return 0;
}
