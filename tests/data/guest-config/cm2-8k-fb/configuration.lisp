(in-package 'cmi)

(eval-when (load eval compile)
  (setq *world-configuration*
        (list
         (make-cm-descriptor
          :name 'cm2emu
          :uccs 1
          :clock-speed :7-mhz
          :clock-delay :none
          :ucc-version 4
          :host-list '((cmfe 0) nil nil nil)
          :property-list '(:ucc-cs-size 65536
                           :fpu-configuration :sprint
                           :fpu-uccs (0)
                           :cm-memory-size-k 64
                           :cm2 t
                           :rev-3-nexus t
                           :io-list (:framebuffer (:backplane 1 :io-board 2 :location "cm2emu" :monitor-id :sony)))
          :sizes '(8192 nil nil nil)))))
