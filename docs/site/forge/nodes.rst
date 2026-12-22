Nodes
=====

A node is a class derived from one of these four. The base says how many children it takes.

.. literalinclude:: ../../../plugins/example/src/example.cpp
   :language: cpp
   :start-after: // docs: condition
   :end-before: // docs: end condition

.. doxygenclass:: poseidon::Action

.. doxygenclass:: poseidon::Condition

.. doxygenclass:: poseidon::Decorator

.. doxygenclass:: poseidon::Composite

What a node is given
--------------------

.. doxygenclass:: poseidon::TickContext

``on_stop`` gets the part of it that reads. A write there does not compile:

.. doxygenclass:: poseidon::ReadContext

.. doxygenenum:: poseidon::Status

.. doxygenenum:: poseidon::StopReason

The class under all four
------------------------

.. doxygenclass:: poseidon::Node
