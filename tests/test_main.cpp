#include "test_suites.hpp"
#include <iostream>

int main() {
    RunCoreLogicSuites();
    RunChromeUiSuites();
    RunV350HygieneSuites();
    std::cout << "All BrowseBai v3.5.0 pure-logic tests passed (213 suites).\n";
    return 0;
}
