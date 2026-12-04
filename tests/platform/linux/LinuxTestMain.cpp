// What TestMain.cpp needs from SandboxTests.cpp, which is Windows': the sandbox worker isn't part of the
// Linux build yet, so the tests never start this exe as a worker.
namespace sd::test
{
    int RunWorkerIfAsked()
    {
        return -1;
    }
}
