You need Docker, and a clone of the repository at its last release:

.. code-block:: sh

   git clone https://github.com/dkreed747/PoseidonCore
   cd PoseidonCore
   git checkout "v$(cat VERSION)"

Then take the image of that release, under the short name that every command uses. It is for x86-64 computers:

.. code-block:: sh

   docker pull "ghcr.io/dkreed747/poseidon-core:$(cat VERSION)"
   docker tag "ghcr.io/dkreed747/poseidon-core:$(cat VERSION)" poseidon-core

On an ARM computer, build it instead, in 5 to 10 minutes. Do the same after each change to Poseidon's own
code. Until then the image from before flies:

.. code-block:: sh

   docker compose -f deploy/compose.yaml build
