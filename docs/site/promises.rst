What stays the same
===================

These five promises begin with version 1.0.0 and hold until 2.0.0. Before 1.0.0 any version may break any
of them, and ``CHANGELOG.md`` then says what to do about it.

.. list-table::
   :header-rows: 1
   :widths: 30 70

   * - What you have
     - What a newer version does with it
   * - A program that uses the API
     - It works as before. A newer API only adds to the operations, fields and words of an older one
   * - A mission, in a file or saved on a Core
     - It loads
   * - The code of a plugin
     - It builds without a change. Build it again for each version: a Core refuses a plugin that was built for
       another Forge ABI
   * - The ``state`` folder of a Core
     - It is read: the saved missions, and the mission that was flying
   * - A team of robots
     - Give all of them the same version. A Core that hears a frame of another version drops it, and says so in
       its log

A mission can also stop loading because of your own plugin. That happens when a node's port, or a field of
a type, is renamed or taken away, and when a new one must be given. A new one with a default breaks
nothing. For the others, give the changed node or type a new name, and keep the old one for as long as you
fly those missions.

What is not promised
--------------------

- **The way back.** An older version may not read what a newer one saved. Copy the ``state`` folder before
  you update.
- **The platform file.** A newer version may ask you to change it.
- **Defaults, and the words of messages.** A program should read the fields of an answer, and not its text.

How it is checked
-----------------

Each promise gets a check that compares the code with the last release. So the checks need a release to
start from, and the first is 0.9.0.

.. list-table::
   :header-rows: 1
   :widths: 30 70

   * - Promise
     - Check
   * - The API only grows
     - ``libs/triton/tests/record_test.cpp``, in every pull request
   * - A mission loads, and the ``state`` folder is read
     - ``deploy/upgrade.sh``. An older Core saves missions and is killed in flight, and the newer one takes
       over. `Not in every pull request yet <https://github.com/dkreed747/poseidoncore/issues/636>`__
   * - A plugin builds without a change
     - `Not written yet <https://github.com/dkreed747/poseidoncore/issues/620>`__
   * - A team of one version
     - A test in ``libs/core_team/tests/team_test.cpp``
