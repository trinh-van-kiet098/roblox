#include "dumper_core.hpp"

int main(int argc, char* argv[]) {
    std::cout << "Orion Dumper\n";
    std::cout << "============================\n\n";

    try {
        DWORD pid = 0;
        std::string outputFile = "Offsets.hpp";

        if (argc >= 2) {
            std::string target = argv[1];
            
            // Try to parse as PID first
            try {
                pid = std::stoul(target);
            } catch (...) {
                // If parsing fails, treat as process name
                RobloxDumper tempDumper;
                pid = tempDumper.FindProcessByName(target);
                if (pid == 0) {
                    std::cerr << "Process not found: " << target << "\n";
                    std::cout << "\nPress Enter to exit...";
                    std::cin.get();
                    return 1;
                }
                std::cout << "Found process: " << target << " (PID: " << pid << ")\n";
            }

            if (argc >= 3) {
                outputFile = argv[2];
            }
        } else {
            // Auto-detect Roblox process
            RobloxDumper tempDumper;
            pid = tempDumper.FindRobloxProcess();
            if (pid == 0) {
                std::cerr << "No Roblox process found. Please make sure Roblox is running.\n";
                std::cout << "\nPress Enter to exit...";
                std::cin.get();
                return 1;
            }
        }

        RobloxDumper dumper;
        
        // Try to connect to kernel driver first
        std::cout << "Attempting to connect to kernel driver...\n";
        if (dumper.ConnectKernel()) {
            std::cout << "Using kernel driver for memory access\n";
        } else {
            std::cout << "Kernel driver not available, using user-mode API\n";
        }
        
        if (!dumper.AttachToProcess(pid)) {
            std::cout << "\nPress Enter to exit...";
            std::cin.get();
            return 1;
        }

        std::cout << "Attached to process " << pid << "\n";

        if (!dumper.FindRobloxBase()) {
            std::cerr << "Failed to find Roblox base address\n";
            std::cout << "\nPress Enter to exit...";
            std::cin.get();
            return 1;
        }

        std::cout << "Finding Roblox version...\n";
        dumper.FindVersion();

        std::cout << "Finding DataModel...\n";
        dumper.FindDataModel();
        
        std::cout << "Dumping classes...\n";
        dumper.DumpClasses();
        
        std::cout << "Saving offsets to " << outputFile << "...\n";
        dumper.SaveDump(outputFile);

        std::cout << "\nDump complete!\n";
    } catch (const std::exception& e) {
        std::cerr << "Error: " << e.what() << "\n";
        std::cout << "\nPress Enter to exit...";
        std::cin.get();
        return 1;
    } catch (...) {
        std::cerr << "Unknown error occurred\n";
        std::cout << "\nPress Enter to exit...";
        std::cin.get();
        return 1;
    }

    std::cout << "\nPress Enter to exit...";
    std::cin.get();
    return 0;
}
