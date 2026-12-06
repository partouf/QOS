# Real-time operating systems: the landscape, and why adoption is limited

Research notes (2026-12-06), from web sources listed at the end. Market
numbers in this area are poor: most "market share" figures come from paid
reports or pages without a method. Where a number is used below, its
source and its weakness are given.

## The short answer

"Limited" needs a qualifier. In device counts RTOSes are everywhere:
FreeRTOS, ThreadX, Zephyr, VxWorks and QNX run in billions of devices. What
is limited is:

1. **How many projects use one at all.** A large share of embedded
   projects use no OS (a "superloop"), and at the top end Linux takes over.
   The RTOS sits in a squeezed middle.
2. **How many RTOSes succeed.** The field is crowded and fragmented; a
   handful take most new designs, and new or independent ones rarely gain
   ground (even Arm's own Mbed OS was ended).
3. **How far the technically best ones spread.** Formally verified or
   very well-designed kernels (seL4 is the clearest case) stay niche.

The reasons are mostly not about the kernel. They are about drivers,
tools, vendors, certification, product lifetimes and people.

## Who uses what

- **JetBrains, State of Embedded 2025** (a developer survey, several
  answers allowed): Linux-based systems 58%, Windows 22%, bare metal 21%,
  FreeRTOS 18%, other RTOSes in smaller niches. A survey of developers who
  use JetBrains tools leans towards bigger systems, so it likely
  understates bare metal and RTOS use.
- **Embedded Market Study** (AspenCore/UBM, the long-running industry
  survey): about 60-70% of projects use some OS or RTOS in recent
  editions, so roughly 30-40% use none. The figures available freely are
  from 2013-2017 editions and a Japanese summary; the current PDFs were not
  read.
- **Linux Foundation, "Zephyr Turns 10"** (March 2026): about 30% of
  organizations standardize on one RTOS, 29% keep a small set, about 20%
  choose per project. Top selection criteria: ecosystem maturity and
  hardware support (tooling, community, documentation, boards), and
  long-term sustainability, since products stay in service 5-10 years or
  more. Open problems named: onboarding, security, certification,
  ecosystem sustainability, long-term maintenance. (A Zephyr-friendly
  source: its own adoption numbers, about 70% of surveyed organizations in
  the US and Canada using Zephyr commercially, describe its respondents,
  not the market.)
- **Movement in 2024-2026**: Zephyr is growing fast (Arduino chose it to
  replace Mbed; silicon vendors such as Silicon Labs ship Zephyr
  distributions); FreeRTOS keeps growing slowly (Amazon); ThreadX went from
  Microsoft (Azure RTOS) to the Eclipse Foundation, with its direction
  unclear and a company (PX5) offering long-term support; QNX made
  non-commercial use free in 2025, under pressure; Micrium uC/OS lost share
  after being acquired (and later open-sourced). No trustworthy share table
  was found; one page gives FreeRTOS 35%, Zephyr 15%, ThreadX 12%, VxWorks
  10%, QNX 6%, without a method.

## Why adoption is limited

### 1. Squeezed from below: bare metal is good enough

For a small device, a loop with interrupt handlers is simpler, smaller and
fully understood by the team. Common arguments: no RTOS API to learn, no
extra RAM and flash, direct hardware control, quick prototypes. The
counter-argument (an RTOS fits in a few KB) is true but doesn't remove the
cost of learning, configuring and debugging one. Teams move to an RTOS
only when the superloop becomes unmaintainable, and many products never
get there. Some experienced developers argue for neither: event-driven
"active object" frameworks instead of threads. In Rust, **Embassy**
(async executors, one stack, no heap) claims to make an RTOS unnecessary
for many uses.

### 2. Squeezed from above: Linux

Once a device has an MMU, networking, a display or a file system, Linux
brings drivers, tools and developers that no RTOS can match. Since Linux
6.12 (September 2024) **PREEMPT_RT is in the mainline kernel** for x86,
ARM64 and RISC-V: real-time Linux is a configuration option, not an
out-of-tree patch. It is not hard real-time in every distribution kernel,
and certification remains hard, but it moves the line: many "soft"
real-time products that would have used an RTOS now use Linux, often with
a small RTOS or bare-metal core beside it (asymmetric multiprocessing).

### 3. Drivers and hardware support, not the kernel

Every survey puts hardware support and ecosystem at the top. A kernel
(scheduler, queues, semaphores) is a few thousand lines; what costs years
is drivers for every peripheral of every chip, board definitions, network
and USB stacks, file systems, bootloaders, debug support. Silicon vendors
supply these for the RTOS they bundle (or their own HAL), so the RTOS
choice is often made by the chip choice. A new RTOS starts with no
drivers, so nobody uses it, so nobody writes drivers for it.

### 4. Vendor lock-in and switching costs

Code written against a vendor's HAL or SDK (STM32 CubeMX is the common
example) has to be largely rewritten to move. There is no RTOS API
standard that won (POSIX is too big for small parts; CMSIS-RTOS stayed
Arm-only; uITRON is Japanese practice), so code is tied to its RTOS too.
Once a product line is built on one stack, switching costs more than any
technical gain. Zephyr's devicetree model is an attempt to make moving
between chips a configuration change rather than a rewrite.

### 5. Product lifetimes and trust in the maintainer

Industrial and automotive products live 10-20 years. Buyers need
confidence that the RTOS, its toolchain and its support will exist that
long. History gives reasons for doubt: Mbed OS (Arm) ends July 2026; Azure
RTOS left Microsoft; uC/OS changed owners; several commercial RTOSes were
absorbed. A small or new project can't offer this assurance, which favours
foundations (Linux Foundation for Zephyr, Eclipse for ThreadX) and big
companies (Amazon for FreeRTOS, Wind River, BlackBerry for QNX).

### 6. Certification

Safety standards (IEC 61508 industrial, ISO 26262 automotive, DO-178C
avionics, IEC 62304 medical) require evidence for every line of the
software: requirements, tests, coverage, a safety manual. One figure
cited by Lynx (from a 2014 talk) is $100-250 per line of code; treat it as
an order of magnitude. Vendors sell pre-certified kernels (SAFERTOS, the
certified twin of FreeRTOS; SEGGER embOS-Safe; VxWorks Cert; PikeOS;
QNX OS for Safety), and the price of that evidence, not the kernel, is
what customers pay for. A new RTOS can't enter these markets without
years of work, and an OS can't be bought "fully certified": the system
around it is still certified as a whole.

### 7. Licensing and price

Commercial RTOSes (VxWorks, QNX, INTEGRITY) charge per-seat and often
per-unit royalties, which rules them out for cheap devices; open ones
(FreeRTOS MIT, Zephyr Apache 2.0, NuttX Apache 2.0) took the volume
market. Copyleft is avoided in firmware (the GPL is a reason some vendors
avoid even Linux in small devices).

### 8. People and skills

Embedded teams are small and conservative; the skills market is FreeRTOS,
vendor SDKs and Linux. A new RTOS has to be learned, debugged without the
usual tools (RTOS-aware debuggers, tracing), and explained to the next
hire. Concurrency bugs (priority inversion, deadlocks, stack overflows)
are a real cost of using any RTOS, and a reason to stay with a superloop.

### 9. Technically better isn't enough: seL4

seL4 is formally verified (its C code proven correct against its
specification) and fast, yet adoption is slow. The reasons given: it is
very low-level ("the assembly language of operating systems"), has few
drivers, needs deep expertise to build a system on, its ecosystem is
fragmented (several frameworks for virtualization and components), and
the proofs must be maintained as the code changes. It is used where
security outweighs everything (an autonomous Boeing helicopter, defence
projects), and the seL4 Foundation exists to lower the barrier.

## The pattern behind all of it

An RTOS is adopted when it removes work for the product team. The kernel
removes little work; drivers, board support, tools, certification
evidence, long-term support and a pool of people who know it remove a
lot. Those are built by ecosystems (chip vendors, foundations, big
companies), not by kernel quality, and they compound: the leaders get more
boards, more users, more drivers. Fragmentation persists because chip
vendors keep bundling their own choice, and because product lifetimes
mean old choices stay in production for decades.

## What this means for QOS

QOS isn't trying to win market share, but the lessons say where an RTOS
on x86 can be interesting and what it would need:

- **Its niche exists**: real-time on x86 multicore is served by PREEMPT_RT
  Linux, QNX, VxWorks, INtime and RTX64 (real-time beside Windows). The
  partitioned design (programs owning whole cores, the kernel and I/O on the
  BSP) is the same idea as the "real-time core beside a general OS"
  pattern that industry uses; measurable worst-case latency is what would
  make it credible.
- **Measure, publish numbers**: the time and timer work and the
  performance counters (`Docs/Perf.md`) are the basis for latency figures,
  which is what real-time users compare first.
- **Drivers are the long pole**: keep the driver model (modules) simple
  and portable; FAT16 and standard formats (ELF) lower the cost of working
  with QOS from other systems.
- **An API others know** helps: POSIX-like or CMSIS-like calls for tasks,
  queues and timers make QOS easier to try than a new API.

## Sources

- JetBrains, [The State of Embedded 2025](https://lp.jetbrains.com/the-state-of-embedded-2025)
- Linux Foundation Research, [Zephyr Turns 10 report (PDF)](https://www.linuxfoundation.org/hubfs/Research%20Reports/ZephyrTurns10_Report_031626.pdf?hsLang=en); Zephyr Project, [How organizations choose and deploy an RTOS](https://zephyrproject.org/how-organizations-choose-and-deploy-rtos/)
- CNX Software, [2017 Embedded Markets Study](https://cnx-software.com/2017/08/15/aspencore-2017-embedded-markets-study-programming-languages-operating-systems-mcu-vendors-and-more) and [2013 Embedded Market Study](https://www.cnx-software.com/2013/05/21/2013-embedded-market-study-software-development-processors/); MONOist, [embedded survey summary (Japanese)](https://monoist.itmedia.co.jp/mn/articles/2004/21/news020_2.html)
- MONOist, [RTOS environment changed drastically in five years (Japanese, July 2025)](https://monoist.itmedia.co.jp/mn/articles/2507/01/news050_2.html)
- Promwad, [Real-Time OS Trends in 2025](https://promwad.com/news/rtos-trends-2025-oems-guide), [RTOS Landscape 2026](https://promwad.com/news/rtos-landscape-2026-security-functional-safety-misra), [SDKs as the new hardware lock-in](https://promwad.com/news/sdk-developer-ecosystem-silicon-choice-embedded-products)
- Unverified share figures: [web-reference-org embedded OS catalog](https://web-reference-org.pages.dev/en/catalog/os/embedded)
- Bare metal vs RTOS: [EmbeddedRelated, From bare-metal to RTOS](https://embeddedrelated.com/showarticle/1008.php); [Arm, Beyond the RTOS](https://developer.arm.com/community/arm-community-blogs/b/embedded-and-microcontrollers-blog/posts/beyond-the-rtos-a-better-way-to-design-real-time-embedded-software); [Liquid Web, Bare metal vs RTOS](https://www.liquidweb.com/blog/bare-metal-vs-rtos/); [opensource.com, open source RTOS](https://opensource.com/article/20/6/open-source-rtos)
- Embassy: [embassy.dev](https://embassy.dev/); [Memfault, Asynchronous Rust on Cortex-M](https://interrupt.memfault.com/blog/embedded-async-rust)
- PREEMPT_RT: [Phoronix, merged for Linux 6.12](https://phoronix.com/news/Linux-6.12-Does-Real-Time); [InfoQ](https://www.infoq.com/news/2024/10/linux-6-12-real-time); [heise](https://heise.de/-10061458); [Wikipedia](https://en.wikipedia.org/wiki/PREEMPT_RT)
- Lock-in: [Applied EE, ecosystem and vendor lock-in](https://applied-ee.github.io/embedded/docs/foundations/choosing-the-right-mcu/ecosystem-and-vendor-lock-in/); [Embedded Computing, RTOS-independent applications](https://embeddedcomputing.com/technology/open-source/linux-freertos-related/as-rtoses-disappear-rtos-independent-applications-keep-you-in-control); [Hackster/Witekio, Zephyr for MCU development](https://hackster.io/Witekio_Software_Services/why-zephyr-is-becoming-the-go-to-for-mcu-development-80f3fb); [NXP, a new way of thinking for MCUs](https://www.nxp.com/company/about-nxp/smarter-world-blog/BL-MCUS-NEEDS-A-NEW-WAY-OF-THINKING); [Ezurio, vendor lock-in in SOM selection](https://www.ezurio.com/resources/blog/vendor-lock-in-in-som-selection)
- Mbed end of life: [Arm](https://www.arm.com/products/iot/mbed-os); [Mbed blog](https://os.mbed.com/blog/entry/Important-Update-on-Mbed/); [Hackaday](https://hackaday.com/2024/07/16/times-up-for-mbed); [Arduino](https://blog.arduino.cc/2024/page/12)
- Certification: [Lynx, cost of RTOS safety certification](https://www.lynx.com/embedded-systems-learning-center/cost-reducing-rtos-safety-certs); [Siemens, developing certified applications](https://blogs.sw.siemens.com/embedded-software/2015/04/13/developing-certified-embedded-applications/); [SAFERTOS](https://FreeRTOS.org/FreeRTOS-Plus/Safety_Critical_Certified/SafeRTOS.html); [SEGGER embOS-Safe](https://segger.com/products/rtos/embos/editions/embos-safe); [VxWorks Cert Edition](https://www.windriver.com/resource/vxworks-cert-edition-product-overview); [Embedded Computing, certification table stakes](https://embeddedcomputing.com/technology/software-and-os/os-filesystems-libraries/rtos-functional-safety-certification-table-stakes-or-not)
- seL4: [arXiv 2501.06234](https://arxiv.org/html/2501.06234v2); [The New Stack, seL4 Foundation](https://thenewstack.io/secure-sel4-microkernel-seeks-to-build-an-ecosystem-with-a-new-foundation/); [Andronick, the seL4 verification journey (PDF)](https://repositum.tuwien.at/bitstream/20.500.12708/81313/1/Andronick-2022-The%20seL4%20Verification%20Journey%20How%20Have%20the%20Challenges%20and%20...-vor.pdf)
