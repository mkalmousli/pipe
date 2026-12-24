// The worker's Python on Android: a program of its own (libpipepy.so), used like `python -s -P -u worker.py ...`.
// Compiled only with PIPE_PYTHON_LAUNCHER, because the host's files are collected with a wildcard.
//
// Why not CPython's own main: there is no Android `python` binary, and the pieces lie apart. The library
// in Python is in the unpacked runtime ($PYTHONHOME); libraries have to be in the APK's library folder under
// names the installer accepts.
#ifdef PIPE_PYTHON_LAUNCHER
#define PY_SSIZE_T_CLEAN
#include <Python.h>
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// `_ssl` lives in libpyext__ssl.so, `a.b` in libpyext_a-b.so.
static const char FINDER[] =
    "import sys\n"
    "def install(folder):\n"
    "    from importlib.machinery import ExtensionFileLoader, ModuleSpec\n"
    "    import os\n"
    "    files = frozenset(os.listdir(folder))\n"
    "    class Finder:\n"
    "        @staticmethod\n"
    "        def find_spec(name, path=None, target=None):\n"
    "            file = 'libpyext_' + name.replace('.', '-') + '.so'\n"
    "            if file not in files:\n"
    "                return None\n"
    "            file = folder + '/' + file\n"
    "            spec = ModuleSpec(name, ExtensionFileLoader(name, file), origin=file)\n"
    "            spec.has_location = True\n"
    "            return spec\n"
    "    sys.meta_path.insert(0, Finder)\n"
    "install(sys.executable.rpartition('/')[0])\n"
    "del install\n";

static int fail(const char *what)
{
    fprintf(stderr, "pipe python: %s\n", what);
    return 1;
}

int main(int argc, char **argv)
{
    char self[4096], path[4096];
    const char *home = getenv("PYTHONHOME");
    ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1);
    if (n <= 0 || n >= (ssize_t)sizeof self - 1) return fail("cannot find itself");
    self[n] = 0;
    if (!home || *home != '/' || strlen(home) > 3000) return fail("PYTHONHOME must name the runtime's python folder");

    // The linker looks for these only in the system's folders when _ssl asks for them. Loaded ones are found by name.
    const char *slash = strrchr(self, '/');
    static const char *const libs[] = {"libcrypto_python.so", "libssl_python.so", "libsqlite3_python.so"};
    for (size_t i = 0; i < sizeof libs / sizeof *libs; i++) {
        snprintf(path, sizeof path, "%.*s/%s", (int)(slash - self), self, libs[i]);
        if (strlen(path) < sizeof path - 1 && !access(path, R_OK) && !dlopen(path, RTLD_NOW | RTLD_GLOBAL))
            fprintf(stderr, "pipe python: %s\n", dlerror());
    }
    PyConfig config;
    PyConfig_InitPythonConfig(&config);
    PyStatus s = PyConfig_SetBytesArgv(&config, argc, argv);   // -s -P -u and the script are understood as usual
    if (!PyStatus_Exception(s)) s = PyConfig_SetBytesString(&config, &config.home, home);
    // With an empty `executable` Python believes to be part of an app and sends stdout to logcat.
    if (!PyStatus_Exception(s)) s = PyConfig_SetBytesString(&config, &config.executable, self);
    if (!PyStatus_Exception(s)) s = PyConfig_SetBytesString(&config, &config.program_name, self);
    config.module_search_paths_set = 1;
    static const char *const parts[] = {"lib/python314.zip", "lib/python3.14"};
    for (size_t i = 0; i < 2 && !PyStatus_Exception(s); i++) {
        snprintf(path, sizeof path, "%s/%s", home, parts[i]);
        wchar_t *wide = Py_DecodeLocale(path, NULL);
        s = wide ? PyWideStringList_Append(&config.module_search_paths, wide) : PyStatus_NoMemory();
        PyMem_RawFree(wide);
    }
    config.site_import = 0;           // nothing is ever installed beside it
    config.write_bytecode = 0;        // the runtime is not ours to change
    config.pathconfig_warnings = 0;
    if (!PyStatus_Exception(s)) s = Py_InitializeFromConfig(&config);
    PyConfig_Clear(&config);
    if (PyStatus_Exception(s)) {
        if (PyStatus_IsExit(s)) return s.exitcode;
        return fail(s.err_msg ? s.err_msg : "cannot start");
    }
    if (PyRun_SimpleString(FINDER)) return fail("cannot install the module finder");
    return Py_RunMain();
}
#endif
