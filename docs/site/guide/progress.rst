Progress that survives
======================

An operator can edit a mission while it flies, and a mission can stop halfway. What must not be done
twice goes in a ``State``, which the Core keeps for the node. In ``src/winch.cpp``, above the last
line:

.. literalinclude:: ../../../plugins/example/src/winch.cpp
   :language: cpp
   :start-after: // docs: progress
   :end-before: // docs: end progress

In ``tests/winch_test.cpp``, above the last line:

.. literalinclude:: ../../../plugins/example/tests/winch_test.cpp
   :language: cpp
   :start-after: // docs: progress
   :end-before: // docs: end progress

=================================  ==================  ==========================================
When                               ``State``           A plain member
=================================  ==================  ==========================================
The node starts a new run          As declared         As it was, so set it in ``on_start``
An operator edits the node's port  As it was           As it was, and ``on_start`` runs
The mission resumes                As it was           Made anew, and ``on_start`` runs
=================================  ==================  ==========================================

- Do not set a ``State`` in ``on_start``: that loses the progress it is there to keep.
- Keep a length of time, never ``ctx.now()``: the clock is another one after a restart.
- If the ``State`` is why you return ``Failure``, set it back first, or the mission fails again at once
  when it resumes.

.. note::

   After a restart within 5 minutes the Core goes on with the mission, and each node has its ``State``
   from the disk. It is written once a second at most, so what the node did last may be missing from it. If you add or
   remove a ``State`` and install the plugin before that restart, the mission cannot go on, and the
   fallback tree flies.

To test that a node goes on after a restart, see "A mission that resumes" in :doc:`../forge/testing`.

Reference: :cpp:class:`poseidon::State`.
