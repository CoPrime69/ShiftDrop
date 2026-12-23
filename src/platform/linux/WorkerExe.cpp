// ShiftDropWorker: the sealed engine host. It only ever runs as a child of ShiftDrop, on the files it was
// given, and gives everything else up before it reads them (src/sandbox/Worker.h).
#include "sandbox/Worker.h"

int main()
{
    return sd::sandbox::WorkerMain(sd::sandbox::WorkerArgs());
}
