#include "SEGGER_RTT.h"
#include "static_composite.hpp"
#include "components.hpp"  // concrete component structs

int main() {
  SEGGER_RTT_Init();
  SEGGER_RTT_WriteString(0, "=== C++23 Static Composition ===\r\n");
  SEGGER_RTT_WriteString(0, "Concept + Fold Expr + ETL tuple/vector\r\n\r\n");

  using MySystem = StaticComposite<LEDBlinker, SystemTick, PhaseTracker>;
  MySystem sys;

  SEGGER_RTT_printf(0, "Components: %u\r\n\r\n", static_cast<unsigned>(MySystem::kCount));

  sys.init_all();

  for (int i = 0; i < 10; ++i) {
    sys.update_all();
    sleep_ms(500);
    sys.print_report();
  }

  SEGGER_RTT_WriteString(0, "\r\nDone.\r\n");
  while (1) {}
}
