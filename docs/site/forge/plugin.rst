Registering a plugin
====================

A plugin is a shared library with one entry point, which names what it adds to the Core.

.. literalinclude:: ../../../plugins/example/src/example.cpp
   :language: cpp
   :start-at: POSEIDON_PLUGIN
   :end-before: // docs: end register

.. doxygendefine:: POSEIDON_PLUGIN

.. doxygenclass:: poseidon::Registry

Manifests
---------

.. doxygenstruct:: poseidon::NodeManifest

.. doxygenstruct:: poseidon::IoManifest

.. doxygenstruct:: poseidon::LinkManifest

.. doxygenfunction:: poseidon::manifest

.. doxygenfunction:: poseidon::make

Versions
--------

.. doxygenvariable:: poseidon::kForgeAbi

.. doxygenfunction:: poseidon::version
