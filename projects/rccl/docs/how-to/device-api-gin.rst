.. meta::
   :description: Configure and use the RCCL device API with GPU-initiated networking
   :keywords: RCCL, ROCm, device API, GIN, GPU-initiated networking

.. _device-api-gin:

Use the RCCL device API and GIN
********************************

The experimental RCCL device API lets GPU kernels communicate through a
device communicator (``ncclDevComm``). GPU-initiated networking (GIN) extends
that API with one-sided puts, signals, counters, and barriers across nodes.

Requirements
============

GIN requires a supported network backend and symmetric memory. For the
host-proxy backend, select ``NCCL_GIN_TYPE=2`` and enable VMM and DMA-BUF
registration with ``NCCL_CUMEM_ENABLE=1`` and ``NCCL_DMABUF_ENABLE=1``.
The ROCm runtime and NIC driver must support exporting and registering the VMM
allocation. Use ``ncclMemAlloc`` and register communication buffers with
``NCCL_WIN_COLL_SYMMETRIC``.

Create a device communicator
============================

Always initialize requirements with
``NCCL_DEV_COMM_REQUIREMENTS_INITIALIZER``. The initializer records the header
version used to compile the application.

.. code-block:: cpp

   ncclDevCommRequirements reqs = NCCL_DEV_COMM_REQUIREMENTS_INITIALIZER;
   reqs.ginConnectionType = NCCL_GIN_CONNECTION_FULL;
   reqs.ginContextCount = 4;       // Hint; inspect devComm.ginContextCount.
   reqs.ginSignalCount = 1;
   reqs.ginCounterCount = 1;
   reqs.ginTrafficClass = 32;      // Optional; unset by default.
   reqs.worldGinBarrierCount = 1;

   ncclDevComm devComm{};
   NCCLCHECK(ncclDevCommCreate(comm, &reqs, &devComm));

GIN contexts and their signal, counter, and queue resources are allocated per
device communicator. Two device communicators backed by the same host
communicator therefore don't alias those resources. ``ginContextCount`` is a
request; use the value returned in ``devComm.ginContextCount`` when assigning
work to contexts.

``ginTrafficClass`` overrides the host communicator traffic class for this
device communicator. An explicit ``NCCL_IB_TC`` or ``NCCL_IB_SL`` setting has
higher priority.

Device code creates an ``ncclGin`` object for one returned context:

.. code-block:: cpp

   ncclGin gin{devComm, contextIndex, NCCL_GIN_RESOURCE_SHARING_GPU};

``NCCL_GIN_RESOURCE_SHARING_GPU`` permits sharing across the GPU;
``NCCL_GIN_RESOURCE_SHARING_CTA`` limits sharing to a CTA. These modes select
resource-sharing behavior on direct device backends. The AMD GIN host-proxy
backend uses the same proxy queue behavior for both modes.

Use world-team barriers and timeouts
====================================

Reserve ``worldGinBarrierCount`` slots to construct a world-team GIN barrier
without manually allocating a barrier handle:

.. code-block:: cpp

   ncclGinBarrierSession<ncclCoopCta> barrier{
       ncclCoopCta(), gin, ncclTeamTagWorld{}, barrierIndex};

   ncclResult_t result = barrier.sync(
       ncclCoopCta(), cuda::memory_order_acq_rel,
       ncclGinFenceLevel::Relaxed, timeoutCycles);

The timeout overload returns ``ncclTimeout`` if all team members don't arrive
within ``timeoutCycles``. Barrier resources for ``ncclGinBarrierSession``,
``ncclLsaBarrierSession``, and ``ncclBarrierSession`` are separate.

Version and backend notes
=========================

``ncclDevComm`` is versioned. Applications containing GIN device code compiled
with RCCL 2.29 headers must be rebuilt for the 2.30 runtime; the runtime rejects
that incompatible combination instead of using the old layout.

The 128-byte, versioned GIN proxy descriptor and per-context proxy progress are
internal implementation details and require no application configuration.
The ``max_rd_atomic`` and ``max_dest_rd_atomic`` changes and the
``doca-gpunetio`` update in the NCCL 2.30 release apply to NVIDIA's GDAKI
backend, not the AMD GIN host-proxy backend.
