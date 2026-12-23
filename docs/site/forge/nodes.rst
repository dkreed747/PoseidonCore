Nodes
=====

A node is a class derived from one of these three. The base says how many children it takes.

.. literalinclude:: ../../../plugins/example/src/example.cpp
   :language: cpp
   :start-after: // docs: condition
   :end-before: // docs: end condition

.. doxygenclass:: poseidon::Action

.. doxygenclass:: poseidon::Condition

.. doxygenclass:: poseidon::Decorator

A plugin adds no node with more children than one. ``Sequence``, ``Fallback`` and ``Parallel`` are the
Core's own, so a mission is read in the same way whatever plugins it uses. The Core refuses a plugin that
registers a composite, and does not start. Build what you need from the three and save it as a subtree
(:doc:`../guide/subtrees`), or put a decorator over one of them.

What a node is given
--------------------

.. doxygenclass:: poseidon::TickContext

``on_stop`` gets the part of it that reads. A write there does not compile:

.. doxygenclass:: poseidon::ReadContext

.. doxygenenum:: poseidon::Status

.. doxygenenum:: poseidon::StopReason

The class under all three
-------------------------

.. doxygenclass:: poseidon::Node
