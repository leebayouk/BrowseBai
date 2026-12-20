#include "test_suites.hpp"
#include <iostream>

int main() {
    RunCoreLogicSuites();
    RunChromeUiSuites();
    RunV350HygieneSuites();
    RunV351OptimizationSuites();
    std::cout << "All BrowseBai v3.5.2 pure-logic tests passed (225 suites).\n";
    return 0;
}
